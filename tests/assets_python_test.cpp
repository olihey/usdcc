// usdcc.assets (docs/in-progress/REMOTE_ASSETS.md §10): the resolver context for Usd.Stage.Open(),
// and listing and looking up, over a transport in memory for fake://. And commands on asset paths
// (docs/done/ASSET_PATH_ACTIONS.md §5): added, shown by scheme, run, and rewriting a path where
// it's written.
#include "python_test_app.h"
#include "test_harness.h"

#include "usdcc/assets/context.h"
#include "usdcc/assets/disk_cache.h"
#include "usdcc/assets/lookup.h"
#include "usdcc/assets/transport.h"
#include "usdcc/scripting/python_runtime.h"

#include <QTemporaryDir>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <thread>

using namespace usdcc::assets;
using usdcc::test::pythonTestApp;

namespace {

// endpoint id -> path -> text
class TextTransport final : public Transport {
public:
    std::map<std::string, std::map<std::string, std::string>> files;

    Result<Entry> stat(const Endpoint& endpoint, const std::string& path, Cancel&) override {
        if (endpoint.id == "down") return Result<Entry>::failure(Status::Unreachable, "no answer");
        if (endpoint.id == "locked") return Result<Entry>::failure(Status::NotAllowed, "HTTP 401");
        const auto found = files[endpoint.id].find(path);
        if (found == files[endpoint.id].end()) return Result<Entry>::failure(Status::Missing);
        Entry entry;
        entry.name = path.substr(path.rfind('/') + 1);
        entry.size = found->second.size();
        entry.etag = std::to_string(std::hash<std::string>()(found->second));
        return Result<Entry>::success(entry);
    }
    Result<std::vector<Entry>> list(const Endpoint& endpoint, const std::string& folder, Cancel& cancel) override {
        using Listed = Result<std::vector<Entry>>;
        if (endpoint.id == "slow") std::this_thread::sleep_for(std::chrono::milliseconds(600));
        if (endpoint.id == "down") return Listed::failure(Status::Unreachable, "no answer");
        if (endpoint.id == "locked") return Listed::failure(Status::NotAllowed, "HTTP 401");
        if (folder != "/" && !folder.empty()) return Listed::failure(Status::Missing);
        std::vector<Entry> entries;
        for (const auto& [path, text] : files[endpoint.id]) entries.push_back(stat(endpoint, path, cancel).value);
        return Listed::success(entries);
    }
    bool canList() const override { return true; }
    Result<Entry> fetch(const Endpoint& endpoint, const std::string& path, const std::filesystem::path& into,
                        const std::string&, Progress&, Cancel& cancel) override {
        Result<Entry> entry = stat(endpoint, path, cancel);
        if (entry.ok()) std::ofstream(into, std::ios::binary) << files[endpoint.id][path];
        return entry;
    }
    // A server's own operations (docs/done/ASSET_PATH_ACTIONS.md §6): "echo" answers with what it
    // got.
    Result<std::string> call(const Endpoint& endpoint, const std::string& path, const std::string& operation,
                             const std::string& json, Cancel& cancel) override {
        if (endpoint.id == "down") return Result<std::string>::failure(Status::Unreachable, "no answer");
        if (operation == "echo") {
            return Result<std::string>::success("{\"endpoint\": \"" + endpoint.id + "\", \"path\": \"" + path +
                                                "\", \"got\": " + json + "}");
        }
        if (operation == "refuse") return Result<std::string>::failure(Status::NotAllowed, "you may not");
        return Transport::call(endpoint, path, operation, json, cancel);
    }
    std::vector<std::string> operations() const override { return {"echo", "refuse"}; }
    // PROD says what the user may do; TEST, slowly, that it doesn't say.
    Result<std::set<std::string>> rights(const Endpoint& endpoint, Cancel& cancel) override {
        if (endpoint.id == "prod") return Result<std::set<std::string>>::success({"read", "move_labels"});
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        return Transport::rights(endpoint, cancel);
    }
};

std::string sphere(double radius) {
    return "#usda 1.0\ndef Sphere \"S\" {\n    double radius = " + std::to_string(radius) + "\n}\n";
}

struct Servers {
    std::shared_ptr<TextTransport> transport = std::make_shared<TextTransport>();
    QTemporaryDir cache;
    Servers() {
        DiskCache::setSharedRoot(std::filesystem::path(cache.path().toStdWString()));
        transport->files["prod"] = {{"/shot.usda", sphere(1)}, {"/wood.png", "png"}};
        transport->files["test"] = {{"/shot.usda", sphere(2)}};
        registerTransport("fake", transport);
        Config config;
        config.environment = "prod";
        for (const char* id : {"prod", "test", "down", "locked", "slow"}) {
            Endpoint& endpoint = config.endpoints[id];
            endpoint.id = id;
            endpoint.scheme = "fake";
            endpoint.url = std::string("fake-") + id;
        }
        config.environments["prod"]["fake"]["studio"] = {"prod"};
        config.environments["test"]["fake"]["studio"] = {"test", "prod"};
        config.environments["down"]["fake"]["studio"] = {"down", "prod"};
        config.environments["locked"]["fake"]["studio"] = {"locked"};
        config.environments["slow"]["fake"]["studio"] = {"slow"};
        setDefaultConfig(config);
        forgetLookups();
    }
    ~Servers() {
        useDefaultConfigFile();
        forgetLookups();
    }
};

bool python(const std::string& code) { return pythonTestApp().python.runString(code); }

}  // namespace

USDCC_TEST(python_assets_context) {
    const Servers servers;
    CHECK(python(R"(
import usdcc.assets as a
from pxr import Ar, Usd
assert a.environments() == ["down", "locked", "prod", "slow", "test"], a.environments()
assert a.default_environment() == "prod"
prod, test = a.context(), a.context("test")
assert prod.environment == "prod", prod.environment
# The name the environment gives, and each server by its id (docs/in-progress/REMOTE_ASSETS.md §4.1).
assert test.names("fake") == ["down", "locked", "prod", "slow", "studio", "test"], test.names("fake")
assert prod == a.context("prod") and prod != test and hash(prod) == hash(a.context("prod"))
assert "test" in repr(test), repr(test)
)"),
          "the contexts of environments");
    CHECK(python(R"(
import usdcc.assets as a
from pxr import Ar, Usd
prod, test = a.context(), a.context("test")
def radius(context):
    stage = Usd.Stage.Open("fake://studio/shot.usda", context)
    return stage.GetPrimAtPath("/S").GetAttribute("radius").Get()
assert radius(prod) == 1 and radius(test) == 2, "each environment's own file"
assert radius(Ar.ResolverContext([test, Ar.DefaultResolverContext(["C:/nowhere"])])) == 2, "beside another context"
with Ar.ResolverContextBinder(test):
    assert "studio~" in Ar.GetResolver().Resolve("fake://studio/shot.usda").GetPathString()
)"),
          "Usd.Stage.Open() takes one");
    CHECK(python(R"(
import usdcc.assets as a
try:
    a.context("nope")
except ValueError as error:
    assert "nope" in str(error)
else:
    assert False
)"),
          "an environment there isn't");
}

USDCC_TEST(python_assets_list_and_stat) {
    const Servers servers;
    CHECK(python(R"(
import usdcc.assets as a
entries = a.list("fake://studio/", "test")
assert [(e.name, e.origin) for e in entries] == [("shot.usda", "test"), ("wood.png", "prod")], entries
assert not entries[1].is_folder and entries[1].size == 3
entry = a.stat("fake://studio/wood.png", "test")
assert entry.origin == "prod" and entry.size == 3, entry
assert a.stat("fake://studio/gone.png") is None
)"),
          "files and where they come from");
    CHECK(python(R"(
import usdcc.assets as a
def raises(kind, call, *args):
    try:
        call(*args)
    except Exception as error:
        return type(error) is kind
    return False
assert raises(FileNotFoundError, a.list, "fake://studio/gone/")
assert raises(ConnectionError, a.stat, "fake://studio/wood.png", "down"), "not prod's file instead"
assert raises(PermissionError, a.list, "fake://studio/", "locked")
assert raises(OSError, a.stat, "C:/a.usda")
assert raises(OSError, a.stat, "fake://nobody/a.usda")
assert raises(ValueError, a.list, "fake://studio/", "nope")
)"),
          "what went wrong");
}

USDCC_TEST(python_assets_let_other_threads_go_on) {
    const Servers servers;
    CHECK(python(R"(
import threading, time
import usdcc.assets as a
ticks, done = [], threading.Event()
def tick():
    while not done.is_set():
        ticks.append(time.monotonic())
        time.sleep(0.01)
thread = threading.Thread(target=tick)
thread.start()
while not ticks:
    time.sleep(0.001)
# Ticks are stamped while their thread holds the GIL, so one stamped inside
# the call's window proves the call let go of it. Counting ticks instead
# failed on busy CI runners, where a 10 ms sleep can take far longer.
start = time.monotonic()
a.list("fake://studio/", "slow")
end = time.monotonic()
done.set()
thread.join()
during = [t for t in ticks if start < t < end]
assert len(during) >= 3, (len(during), end - start)
)"),
          "the GIL is released while a server is asked");
}

// A server's own operations, what the user may do, forgetting, and in_background
// (docs/done/ASSET_PATH_ACTIONS.md §6, §7): from Python, with the login left in C++.
USDCC_TEST(python_assets_server_calls) {
    Servers servers;
    CHECK(python(R"PY(
import time
import usdcc.assets as a

assert a.operations("fake://studio/x.usda") == ["echo", "refuse"] and a.operations("/local/a.usda") == []
got = a.call("fake://studio/wood.png", "echo", {"label": "approved"}, environment="test")
assert got == {"endpoint": "prod", "path": "/wood.png", "got": {"label": "approved"}}, got
assert a.call("fake://studio/shot.usda", "echo", environment="test")["endpoint"] == "test", "the upper has it"
for operation, environment, error in (("refuse", "test", PermissionError), ("nothing", "test", NotImplementedError),
                                      ("echo", "down", ConnectionError)):
    try:
        a.call("fake://studio/shot.usda", operation, environment=environment)
    except error:
        pass
    else:
        assert False, (operation, environment)

# A command's ctx.can(): AskingServer while TEST hasn't said, its menu greyed, never waiting.
a.add_path_action("test.label", "Move Label...", lambda ctx: None,
                  disabled=lambda ctx: None if ctx.can("move_labels") else "You may not move labels.")
mine = lambda context: {id: why for id, _, why in a.applicable_path_actions(context) if id.startswith("test.")}
test = a.path_context("fake://test/shot.usda")
assert mine(test) == {"test.label": "Asking the server…"}, mine(test)
try:
    test.can("move_labels")
except a.AskingServer:
    pass
else:
    assert False, "not known yet"
for _ in range(300):
    if mine(test)["test.label"] is None:
        break
    time.sleep(0.01)
assert mine(test) == {"test.label": None}, "a server that doesn't say: allowed"

# Asked and waited for, from a script.
assert a.rights("fake://studio/wood.png", environment="test", origin="prod") == {"read", "move_labels"}
assert a.rights("fake://studio/shot.usda", environment="test") is None, "TEST doesn't say"
prod = a.path_context("fake://prod/wood.png")
assert prod.can("move_labels") and not prod.can("administer")
prod.forget()
a.forget(["fake://studio/shot.usda", "fake://nowhere/x"], environment="test")

# in_background: the work on another thread, done on the main one.
seen = []
a.in_background(lambda: a.call("fake://prod/wood.png", "echo", 1), seen.append).join()
for _ in range(500):
    if seen:
        break
    try:
        from PySide6 import QtCore
        QtCore.QCoreApplication.processEvents()
    except ImportError:
        pass
    time.sleep(0.01)
assert seen and seen[0]["got"] == 1, seen
assert a.remove_path_action("test.label")
)PY"),
          "the Python checks pass");
}

// A resolver's revisions from Python (docs/done/ASSET_PATH_ACTIONS.md §4): its versioning's three
// calls, the list asked of the server the path is on, a failure an error.
USDCC_TEST(python_assets_revisions) {
    Servers servers;
    CHECK(python(R"PY(
import threading
import usdcc.assets as a

assert a.parse_file_pin("fake://studio/chars/hero.usda@12") == ("fake://studio/chars/hero.usda", "12")
assert a.with_file_pin("fake://studio/chars/hero.usda", "approved") == "fake://studio/chars/hero.usda@approved"
assert a.parse_pin("fake://studio/shot.usda") is None, "no versioning yet"
assert a.revisions("fake://studio/shot.usda", environment="test") is None


class Versions:
    def __init__(self):
        self.asked = []

    def parse(self, path):
        return a.parse_file_pin(path)

    def with_pin(self, path, pin):
        return a.with_file_pin(path, pin)

    def revisions(self, path, server):
        self.asked.append((path, server))
        return [a.Revision("14", (), 300.0, "ana", "rim light"),
                {"id": "12", "labels": ["approved"], "time": 200, "by": "ben"},
                {"id": 11}]


versions = Versions()
a.register_versioning("fake", versions)
try:
    assert a.parse_pin("fake://studio/chars/hero.usda@approved") == ("fake://studio/chars/hero.usda", "approved")
    assert a.parse_pin("./chars/hero.usda") is None, "a relative path has no pin of its own"
    assert a.with_pin("fake://studio/chars/hero.usda", "12") == "fake://studio/chars/hero.usda@12"
    got = a.revisions("fake://studio/shot.usda", environment="test")
    assert [r.id for r in got] == ["14", "12", "11"], got
    assert got[1] == a.Revision("12", ("approved",), 200.0, "ben", ""), got[1]
    assert versions.asked[-1][0] == "/shot.usda" and versions.asked[-1][1], versions.asked
    assert a.labels("fake://studio/shot.usda", environment="test") is None, "a versioning without a list of labels"

    # The labels its server has (docs/done/REVISION_LABELS.md section 4.4).
    class Listed(Versions):
        def labels(self, server):
            self.asked.append(("labels", server))
            return [a.LabelKind("approved", "Signed off", True, "labels", "green"), {"name": "review", "needs": "write"},
                    {"name": "old", "retired": True}]

    listed = Listed()
    a.register_versioning("fake", listed)
    kinds = a.labels("fake://studio/shot.usda", environment="test")
    assert [kind.name for kind in kinds] == ["approved", "review", "old"], kinds
    assert kinds[0] == a.LabelKind("approved", "Signed off", True, "labels", "green", False), kinds[0]
    assert kinds[1] == a.LabelKind("review", "", False, "write", "", False) and kinds[2].retired, kinds
    assert listed.asked[-1][0] == "labels" and listed.asked[-1][1], listed.asked

    class Broken(Versions):
        def revisions(self, path, server):
            raise RuntimeError("the tracker is down")

    a.register_versioning("fake", Broken())
    try:
        a.revisions("fake://studio/shot.usda", environment="test")
    except OSError as error:
        assert "the tracker is down" in str(error), error
    else:
        assert False, "raised"

    # A resolver of its own, with no server here: the whole URI.
    a.register_versioning("plain", versions)
    assert [r.id for r in a.revisions("plain://tracker/set@3/a.usda")] == ["14", "12", "11"]
    assert versions.asked[-1] == ("plain://tracker/set@3/a.usda", ""), versions.asked[-1]
finally:
    a.register_versioning("plain", None)
    a.register_versioning("fake", None)
assert a.parse_pin("fake://studio/shot.usda") is None, "taken away"
)PY"),
          "the Python checks pass");
}

USDCC_TEST(python_assets_path_actions) {
    CHECK(python(R"PY(
import usdcc.assets as a
from pxr import Sdf, Usd

# Registering, listing, replacing, removing.
seen = []
a.add_path_action("test.copy", "Copy Link", lambda ctx: seen.append(ctx), schemes=["WebDAV"])
a.add_path_action("test.s3", "S3 Only", lambda ctx: None, schemes=["s3"])
a.add_path_action("test.greyed", "Approve...", lambda ctx: None,
                  disabled=lambda ctx: "You may not move labels." if ctx.scheme == "webdav" else None,
                  confirm="Approve {name}?")
a.add_path_action("test.broken", "Broken", lambda ctx: None, applies=lambda ctx: 1 / 0)
a.add_path_action("test.fails", "Fails", lambda ctx: (_ for _ in ()).throw(ConnectionError("no server")))
ids = [action.id for action in a.path_actions()]
assert ids[-5:] == ["test.copy", "test.s3", "test.greyed", "test.broken", "test.fails"], ids
copy = [action for action in a.path_actions() if action.id == "test.copy"][0]
assert copy.schemes == ("webdav",), copy  # lowercased
a.add_path_action("test.copy", "Copy Link to Revision", lambda ctx: seen.append(ctx), schemes=["webdav"])
assert [action.label for action in a.path_actions() if action.id == "test.copy"] == ["Copy Link to Revision"], "replaced"
assert [action.id for action in a.path_actions()][-5] == "test.copy", "in its place"
try:
    a.add_path_action("test.nolabel", "", lambda ctx: None)
except ValueError:
    pass
else:
    assert False, "a command without a label"

# What a menu shows: by scheme, greyed with the reason, a broken applies left out.
picked = a.path_context("webdav://studio/chars/Crate.usd")
assert picked.place == "picker" and picked.scheme == "webdav" and picked.name == "Crate.usd", picked.name
assert picked.stage is None and picked.sites == [] and picked.why_not_rewritable(), "nothing written"
assert picked.state == "unknown", picked.state
shown = {id: (label, why) for id, label, why in a.applicable_path_actions(picked)}
assert "test.copy" in shown and "test.s3" not in shown and "test.broken" not in shown, shown
assert shown["test.greyed"] == ("Approve...", "You may not move labels."), shown["test.greyed"]
local = {id for id, _, _ in a.applicable_path_actions(a.path_context("/show/a.usd"))}
assert "test.copy" not in local and "test.fails" in local, local
memory = Sdf.Layer.CreateAnonymous(".usda")
assert not [id for id, _, _ in a.applicable_path_actions(a.path_context(memory.identifier)) if id.startswith("test.")], \
    "an in-memory layer is no file"

# Running one: the context, and what it raised.
a.run_path_action("test.copy", picked)
assert len(seen) == 1 and seen[0].asset_path == "webdav://studio/chars/Crate.usd", seen
try:
    a.run_path_action("test.fails", picked)
except RuntimeError as error:
    assert "no server" in str(error), str(error)
else:
    assert False, "its error"
try:
    a.run_path_action("test.gone", picked)
except RuntimeError:
    pass
else:
    assert False, "a command there isn't"

# An attribute's value, written in a weaker sublayer: rewritten there, from a command.
weak = Sdf.Layer.CreateAnonymous(".usda")
weak.ImportFromString('#usda 1.0\ndef Xform "T" {\n    asset tex = @./a.usda@\n}\n')
root = Sdf.Layer.CreateAnonymous(".usda")
root.subLayerPaths.append(weak.identifier)
stage = Usd.Stage.Open(root)
context = a.attribute_path_context(stage, "/T.tex")
assert context.place == "asset_field" and context.asset_path == "./a.usda", context.asset_path
assert context.stage == stage, "OpenUSD's own Usd.Stage"
assert context.sites == [("value", weak.identifier, "/T.tex", "./a.usda")], context.sites
assert context.why_not_rewritable() is None
a.add_path_action("test.pin", "Pin to Revision 12", lambda ctx: ctx.replace_path("./a@12.usda"))
a.run_path_action("test.pin", context)
assert stage.GetAttributeAtPath("/T.tex").Get().path == "./a@12.usda", "pinned"
assert not root.GetPrimAtPath("/T"), "in the weaker layer, not the edit target"
# A context is what was written when it was made: a fresh one for the pinned value.
context = a.attribute_path_context(stage, "/T.tex")
changed, refused = context.rewrite(lambda path: path.replace("@12", ""))
assert (changed, refused) == (1, []) and stage.GetAttributeAtPath("/T.tex").Get().path == "./a.usda", (changed, refused)
def raising(path):
    raise KeyError(path)
try:
    context.rewrite(raising)
except KeyError:
    pass
assert stage.GetAttributeAtPath("/T.tex").Get().path == "./a.usda", "a rewrite that raised changed nothing"
assert picked.replace_path("x.usd") == (0, []), "nothing written, nothing changed"
try:
    a.attribute_path_context(stage, "/T.nope")
except ValueError:
    pass
else:
    assert False, "no such attribute"

# Several at once (several Dependencies rows): run_many once, else run on each.
weak.ImportFromString('#usda 1.0\ndef Xform "T" {\n    asset tex = @./a.usda@\n    asset other = @./b.usda@\n}\n')
both = [a.attribute_path_context(stage, "/T.tex"), a.attribute_path_context(stage, "/T.other")]
batches = []
a.add_path_action("test.batch", "Batch", lambda ctx: None, run_many=lambda ctxs: batches.append([c.name for c in ctxs]))
a.add_path_action("test.only_a", "Only a", lambda ctx: None, applies=lambda ctx: ctx.asset_path == "./a.usda")
ids = [entry[0] for entry in a.applicable_path_actions(both) if entry[0].startswith("test.")]
assert "test.batch" in ids and "test.pin" in ids and "test.only_a" not in ids, ids
a.run_path_action("test.batch", both)
assert batches == [["a.usda", "b.usda"]], batches
a.run_path_action("test.pin", both)
values = [stage.GetAttributeAtPath(p).Get().path for p in ("/T.tex", "/T.other")]
assert values == ["./a@12.usda", "./a@12.usda"], values
try:
    a.run_path_action("test.fails", both)
except RuntimeError:
    pass
else:
    assert False, "an error from several, raised"

for id in ["test.copy", "test.s3", "test.greyed", "test.broken", "test.fails", "test.pin", "test.batch",
           "test.only_a"]:
    assert a.remove_path_action(id), id
assert not a.remove_path_action("test.copy"), "already gone"
assert not [action for action in a.path_actions() if action.id.startswith("test.")]
)PY"),
          "add_path_action(), what a menu shows, running one, rewriting the path");
}

// docs/done/ASSET_PATH_ACTIONS.md §5.5: commands on the servers, for the status bar's environment
// menu and the Asset Servers editor's row menu.
USDCC_TEST(python_assets_server_actions) {
    Servers servers;
    CHECK(python(R"PY(
import usdcc.assets as a

seen = []
a.add_server_action("test.web", "Open the Server's Web Page", lambda ctx: seen.append(ctx), schemes=["Fake"])
a.add_server_action("test.s3", "S3 Only", lambda ctx: None, schemes=["s3"])
a.add_server_action("test.rows", "Labels/Manage Labels...", lambda ctx: None, applies=lambda ctx: ctx.place == "server")
a.add_server_action("test.broken", "Broken", lambda ctx: None, applies=lambda ctx: 1 / 0)
a.add_server_action("test.fails", "Fails", lambda ctx: (_ for _ in ()).throw(ConnectionError("no server")))
assert [action.id for action in a.server_actions()] == ["test.web", "test.s3", "test.rows", "test.broken",
                                                         "test.fails"], a.server_actions()
assert a.server_actions()[0].schemes == ("fake",), "lowercased"
try:
    a.add_server_action("test.nolabel", "", lambda ctx: None)
except ValueError:
    pass
else:
    assert False, "a command without a label"

# An environment's servers: its stacks', each once, top first.
test = a.server_context("test")
assert test.place == "environment" and test.environment == "test", test.place
assert [server.id for server in test.servers] == ["test", "prod"], test.servers
assert test.server("prod").url == "fake-prod" and test.server("nas") is None
assert [server.id for server in test.servers_of("fake")] == ["test", "prod"] and test.servers_of("s3") == []
assert [server.id for server in a.server_context().servers] == ["prod"], "the default environment"
try:
    a.server_context("nowhere")
except ValueError:
    pass
else:
    assert False, "an environment there isn't"

# What a menu shows: by scheme, by applies, a broken applies left out.
assert a.applicable_server_actions(test) == [("test.web", "Open the Server's Web Page"), ("test.fails", "Fails")], \
    a.applicable_server_actions(test)
row = a.server_context(server="locked")
assert row.place == "server" and row.environment == "" and [server.id for server in row.servers] == ["locked"]
assert [id for id, label in a.applicable_server_actions(row)] == ["test.web", "test.rows", "test.fails"]

a.run_server_action("test.web", test)
assert len(seen) == 1 and seen[0].environment == "test", seen
try:
    a.run_server_action("test.fails", row)
except RuntimeError as error:
    assert "no server" in str(error), error
else:
    assert False, "its error, raised"

for id in ["test.web", "test.s3", "test.rows", "test.broken", "test.fails"]:
    assert a.remove_server_action(id), id
assert not a.remove_server_action("test.web") and a.server_actions() == []
)PY"),
          "add_server_action(), its context, what a menu shows, running one");
}
