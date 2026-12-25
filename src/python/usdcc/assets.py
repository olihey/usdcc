"""usdcc.assets: USD assets on servers (docs/in-progress/REMOTE_ASSETS.md section 10).

    import usdcc.assets
    from pxr import Usd

    for entry in usdcc.assets.list("webdav://studio/chars/"):
        print(entry.name, entry.origin)

    stage = Usd.Stage.Open("webdav://studio/shot.usd", usdcc.assets.context("test"))

In the app and in a plain python. Every call here that asks a server waits for its answer, with
the GIL released, so other threads go on; on the app's main thread the app waits too. Nothing
here gives out a password or a token.

To open a stage in the app, ``usdcc.usd.open_stage()`` chooses the environment as File > Open
Stage does.

Commands on an asset path (docs/done/ASSET_PATH_ACTIONS.md section 5), in every menu that shows one:

    def open_in_tracker(ctx):
        webbrowser.open("https://tracker.studio/find?path=" + ctx.resolved_path)

    def activate(plugin):
        usdcc.assets.add_path_action(plugin.id + ".tracker", "Open in Tracker", open_in_tracker,
                                     schemes=["webdav"])

Commands on the servers themselves (section 5.5), in the status bar's environment menu and the
Asset Servers editor's row menu, come from ``add_server_action()``.

A resolver's revisions (section 4) come from ``register_versioning()``.
"""

from __future__ import annotations

import json as _json
import logging as _logging
import threading as _threading
from dataclasses import dataclass
from typing import TYPE_CHECKING, Any, Callable, NoReturn

from usdcc import _plugins
from usdcc.usd import _native

if TYPE_CHECKING:
    import builtins
    from collections.abc import Iterable

    from pxr import Ar, Usd


@dataclass(frozen=True)
class Entry:
    """A file or a folder on a server."""

    name: str
    is_folder: bool
    size: int
    modified: float  # seconds since the epoch; 0 when the server doesn't say
    etag: str  # what tells its versions apart; may be empty
    origin: str  # the server it comes from: an endpoint of the stack behind the name


def _fail(status: str, message: str, path: str) -> NoReturn:
    kind = {"not allowed": PermissionError, "unreachable": ConnectionError, "missing": FileNotFoundError}.get(
        status, OSError
    )
    raise kind(f"{path}: {message or status}")


def environments() -> builtins.list[str]:
    """The environments the configuration has."""
    return _native.asset_environments()


def default_environment() -> str:
    """The one a stage opens in when none is asked for; empty when there's none."""
    return _native.asset_default_environment()


def context(environment: str | None = None) -> Ar.ResolverContext:
    """The resolver context of `environment` (None: the default one), for ``Usd.Stage.Open()``,
    ``Ar.ResolverContext()`` and ``Ar.ResolverContextBinder()``. A ``Context``: its
    ``environment``, and ``names(scheme)``, the servers' names. ValueError when there's no
    such environment."""
    return _native.asset_context(environment or "")


def list(path: str, environment: str | None = None) -> builtins.list[Entry]:
    """What's in the folder `path` names ("webdav://studio/chars/"), sorted by name: all the
    stack's servers together, the upper one's file where several have it. FileNotFoundError,
    PermissionError, ConnectionError, or OSError for anything else that went wrong (a
    protocol that can't list, such as plain http)."""
    status, result = _native.asset_list(path, environment or "")
    if status:
        _fail(status, result, path)
    return [Entry(*entry) for entry in result]


def stat(path: str, environment: str | None = None) -> Entry | None:
    """The file `path` names, from the first server of the stack that has it. None when the
    servers answered and none has it; a server that didn't answer is a ConnectionError, as it
    is for a stage: the next server's file isn't taken instead."""
    status, result = _native.asset_stat(path, environment or "")
    if status == "missing":
        return None
    if status:
        _fail(status, result, path)
    return Entry(*result)


# A server's own operations (docs/done/ASSET_PATH_ACTIONS.md section 6).

#: Raised by a command context's ``can()`` while the server hasn't said what the user may do. A
#: command's ``applies`` or ``disabled`` that lets it through is shown greyed, "Asking the
#: server...", and the open menu updates when the answer comes.
AskingServer = getattr(_native, "AskingServer", RuntimeError)


def call(path: str, operation: str, data: Any = None, environment: str | None = None) -> Any:
    """Runs the operation `operation` of the server `path` is on ("put_label"), sending `data` as
    JSON, and returns the server's answer, parsed (None for none). The server is the one of the
    stack that has `path`, as for ``stat()``; the login stays in usdcc, which no script sees.
    NotImplementedError for an operation the protocol hasn't (``operations()`` lists them),
    PermissionError for one the server refused, ConnectionError, or OSError. Waits: from a
    command, call it in ``in_background()``."""
    status, answer = _native.asset_call(path, environment or "", operation, _json.dumps({} if data is None else data))
    if status == "not supported":
        raise NotImplementedError(f"{path}: {answer or operation}")
    if status:
        _fail(status, answer, path)
    return _json.loads(answer) if answer.strip() else None


def operations(path: str) -> builtins.list[str]:
    """The operations ``call()`` has for `path`'s protocol; no server is asked."""
    return _native.asset_operations(path)


def rights(path: str, environment: str | None = None, origin: str | None = None) -> set[str] | None:
    """What the user may do on the server `path` is on ("read", "write", "move_labels"), asked of
    it: of `origin` (an endpoint's id, a context's ``origin``) or else the stack's first. None
    when its servers don't say. Waits; a command's menu uses ``ctx.can()``, which doesn't."""
    status, result = _native.asset_rights(path, environment or "", origin or "")
    if status == "not supported":
        return None
    if status:
        _fail(status, result, path)
    return set(result)


def forget(paths: Iterable[str], environment: str | None = None) -> None:
    """Forgets what servers answered about `paths` and their folders: the next resolve asks again,
    and the panels show the new answer when it comes. After a command changed them on the server
    (a label moved); a command's context has ``ctx.forget()`` for its own path."""
    _native.asset_forget([str(path) for path in paths], environment or "")


# --- Revisions (docs/done/ASSET_PATH_ACTIONS.md section 4) --------------------


@dataclass(frozen=True)
class Revision:
    """A revision of a file on a server, as its protocol's versioning says."""

    id: str  # what goes into a pin: "12"
    labels: tuple[str, ...] = ()  # the labels on it: ("approved",)
    time: float = 0.0  # seconds since the epoch; 0 when the server doesn't say
    by: str = ""
    note: str = ""


def register_versioning(scheme: str, versioning: Any) -> None:
    """Gives `scheme`'s paths revisions: the revision button and the Revision menu, Pin to This
    Revision and Use Newest, for a resolver written in Python. `versioning` has three methods:

    - ``parse(path)``: ``(base, pin)``, the path without its pin and the pin ("" for the newest);
    - ``with_pin(path, pin)``: the path pinned to `pin`, or to the newest for "";
    - ``revisions(path, server)``: the file's revisions, newest first, each a ``Revision`` or a
      dict with its fields. `server` is the URL of the server usdcc found `path` on, or "" when
      usdcc has no server for the scheme, and `path` then is the whole URI.

    One with a fourth, ``labels(server)``, has a list of the labels its revisions can have, each
    a ``LabelKind`` or a dict with its fields: the Label menu is made from it, and puts one on
    with the server's operation ``put_label`` and takes it off with ``remove_label``.

    ``parse`` and ``with_pin`` are called while a menu is built: text only, no network.
    ``revisions`` and ``labels`` are called on another thread. None takes the scheme's versioning away; a
    plugin's goes when it's reloaded. ``parse_file_pin()`` and ``with_file_pin()`` are the
    asset server's way, a pin after the file's name (``chars/hero.usda@12``)."""
    _native.asset_versioning_register(scheme, versioning)
    if versioning is not None:
        _plugins.note("Revisions", scheme + "://")
        _plugins.track(lambda: _native.asset_versioning_register(scheme, None))


def parse_pin(path: str) -> tuple[str, str] | None:
    """``(base, pin)`` for a path whose scheme has revisions, else None (a relative path never
    has: it follows its layer)."""
    parsed = _native.asset_versioning_parse(path)
    return None if parsed is None else (parsed[0], parsed[1])


def with_pin(path: str, pin: str) -> str | None:
    """`path` pinned to `pin` ("12", "approved"), or to the newest for ""; None when its scheme
    has no revisions."""
    return _native.asset_versioning_with_pin(path, pin)


def revisions(path: str, environment: str | None = None, origin: str | None = None) -> builtins.list[Revision] | None:
    """The revisions of the file `path` names, newest first, asked of its server (of `origin`,
    an endpoint's id, else its stack's first). None when its scheme has no revisions. Waits."""
    status, result = _native.asset_revisions(path, environment or "", origin or "")
    if status == "not supported":
        return None
    if status:
        _fail(status, result, path)
    return [Revision(id, tuple(labels), time, by, note) for id, labels, time, by, note in result]


@dataclass(frozen=True)
class LabelKind:
    """One of the labels a server has for its revisions (docs/done/REVISION_LABELS.md section
    3.1)."""

    name: str  # "approved"
    description: str = ""
    unique: bool = False  # on one revision of a file at a time: put on another, it moves
    needs: str = "labels"  # the right to put it on and take it off
    color: str = ""  # "green", "amber", "red", "blue" or "grey"; "" for none
    retired: bool = False  # read where it is, and taken off, but not put on any more


def labels(path: str, environment: str | None = None, origin: str | None = None) -> builtins.list[LabelKind] | None:
    """The labels the server `path` is on has for its revisions, in the order it shows them:
    only these go on a revision, with ``call(path, "put_label", {"label": "approved",
    "revision": 12})``, and come off with ``"remove_label"``. None when its protocol has no list.
    Waits."""
    status, result = _native.asset_labels(path, environment or "", origin or "")
    if status == "not supported":
        return None
    if status:
        _fail(status, result, path)
    return [LabelKind(*kind) for kind in result]


def parse_file_pin(path: str) -> tuple[str, str]:
    """``(base, pin)`` of a pin after the file's name: ``chars/hero.usda@12`` is
    ``("chars/hero.usda", "12")``. Only a name with an extension takes one: ``me@studio.txt``
    is a plain name. For a versioning to use."""
    base, pin = _native.asset_parse_file_pin(path)
    return base, pin


def with_file_pin(path: str, pin: str) -> str:
    """`path` pinned to `pin` after its name, or without a pin for "". A name without an
    extension can't be pinned, and comes back as it is."""
    return _native.asset_with_file_pin(path, pin)


_main_thread_caller = None


def _on_main_thread(function: Callable[[], object]) -> None:
    """`function` on the app's main thread, from any thread: through Qt's event loop when the app
    runs one, else right away, on this thread."""
    global _main_thread_caller
    try:
        from PySide6 import QtCore
    except ImportError:
        QtCore = None
    app = QtCore.QCoreApplication.instance() if QtCore else None
    if app is None:
        function()
        return
    if _main_thread_caller is None:

        class _Caller(QtCore.QObject):
            call = QtCore.Signal(object)

        _main_thread_caller = _Caller()
        _main_thread_caller.moveToThread(app.thread())
        _main_thread_caller.call.connect(lambda queued: queued(), QtCore.Qt.ConnectionType.QueuedConnection)
    _main_thread_caller.call.emit(function)


def in_background(work: Callable[[], Any], done: Callable[[Any], object] | None = None) -> _threading.Thread:
    """Runs ``work()`` on another thread, so that the app doesn't wait for a server, then
    ``done(result)`` on the main thread (in a plain Python, right after, on that thread): what a
    command that calls ``call()`` does. What ``work`` raises is shown as a toast, and ``done``
    isn't called. Returns the thread."""

    def run() -> None:
        try:
            result = work()
        # Any failure is shown to the user, as a command's own is.
        except Exception as error:  # noqa: BLE001
            _logging.getLogger("usdcc.assets").error(
                "%s", error, exc_info=True, extra={"usdcc_toast": True}
            )
            return
        if done is not None:
            _on_main_thread(lambda: done(result))

    thread = _threading.Thread(target=run, name="usdcc.assets.in_background", daemon=True)
    thread.start()
    return thread


# Commands on an asset path (docs/done/ASSET_PATH_ACTIONS.md section 5).

#: What a command gets. Its properties: ``place`` (where it's shown: "asset_field", "layer",
#: "dependency", "arc", "picker" (the Open dialog) or "text" (the USDA view)), ``asset_path`` (as
#: written), ``state`` ("found", "missing", "resolving" or "unknown"), ``resolved_path``, ``scheme``
#: ("" for a local file), ``origin`` (the server that answered), ``environment``, ``name`` (the
#: file's), ``stage`` (a Usd.Stage, or None in the Open dialog) and ``sites`` (where it's written:
#: (kind, layer identifier, spec path, the path as written there) tuples, kind being "sublayer",
#: "reference", "payload" or "value"). Its methods:
#:
#: - ``why_not_rewritable()``: why nothing can be rewritten, or None when something can.
#: - ``replace_path(new_path, step=None)``: every site's path replaced, as one undo step named
#:   `step` (by default the command's label). Returns (how many changed, the refused sites, each
#:   with its reason last).
#: - ``rewrite(function, step=None)``: each site's path replaced by ``function(path)``, so that
#:   "./a.usd" and "../x/a.usd" keep their own spelling. Returns as replace_path() does.
PathContext = getattr(_native, "AssetPathContext", None)


@dataclass(frozen=True)
class PathAction:
    """A command, as the menus have it."""

    id: str
    label: str
    schemes: tuple[str, ...]
    confirm: str


def add_path_action(id: str, label: str, run: Callable[[PathContext], object],
                    applies: Callable[[PathContext], bool] | None = None,
                    disabled: Callable[[PathContext], str | None] | None = None,
                    schemes: Iterable[str] = (), confirm: str = "",
                    run_many: Callable[[builtins.list[PathContext]], object] | None = None) -> None:
    """Adds a command to the menus of asset paths: the asset field's, the Layer Editor's,
    Dependencies', the composition arcs' and the Open dialog's. ``run(ctx)`` does it; an exception
    is shown to the user. ``schemes`` are the URI schemes it's for ("webdav", "lib"; "" for local
    files), none for every path; ``applies(ctx)`` leaves it out of a menu when false;
    ``disabled(ctx)`` greys it out with the reason it returns, None to leave it usable. Both are
    asked each time a menu opens, so they must not wait for a server. ``confirm`` is a question
    asked before it runs: "{name}" and "{path}" stand for the file's name and its path. "Group/Action"
    makes a submenu. Adding one with the same ``id`` again replaces it.

    With several files selected (Dependencies), a menu offers the commands every one of them
    has, and runs one on them all: ``run_many(contexts)`` once, when given (one request to the
    server for all of them), else ``run`` on each. Either way their rewrites are one undo step,
    and ``confirm`` is asked once, "{name}" listing the files."""
    _native.asset_path_action_add(id, label, [str(scheme) for scheme in schemes], run, applies, disabled, confirm,
                                  run_many)
    _plugins.note("Asset path action", label)
    _plugins.track(lambda: remove_path_action(id))


def remove_path_action(id: str) -> bool:
    """Takes out a command added with ``add_path_action()``; False when there's none with that id."""
    return bool(_native.asset_path_action_remove(id))


def path_actions() -> builtins.list[PathAction]:
    """The commands plugins and scripts added, in menu order. The app's own block (Open as Stage,
    Copy Path, ...) comes before them in every menu, and isn't listed here."""
    return [PathAction(id, label, tuple(schemes), confirm)
            for id, label, schemes, confirm in _native.asset_path_actions()]


#: What a server command gets (docs/done/ASSET_PATH_ACTIONS.md section 5.5): ``place``
#("environment" : from the status bar's environment menu, "server" from a row of the Asset Servers
#editor), : ``environment`` (empty for a row) and ``servers``, the environment's servers in the
#order its : stacks name them, or the row's one. A server (``AssetServer``) has ``id``, ``scheme``,
#``url``, : ``mirrors``, ``credential`` (an id, never a secret), ``read_only``, ``optional`` and
#: ``options``. ``server(id)`` is the one with that id, or None; ``servers_of(scheme)`` those of
#: one protocol.
ServerContext = getattr(_native, "AssetServerContext", None)


@dataclass(frozen=True)
class ServerAction:
    """A server command, as the menus have it."""

    id: str
    label: str
    schemes: tuple[str, ...]


def add_server_action(id: str, label: str, run: Callable[[ServerContext], object],
                      applies: Callable[[ServerContext], bool] | None = None,
                      schemes: Iterable[str] = ()) -> None:
    """Adds a command on asset servers to the status bar's environment menu and the Asset Servers
    editor's row menu: "Open the Server's Web Page", "Manage Labels...". ``run(ctx)`` does it; an
    exception is shown to the user. ``schemes`` are the protocols it's for ("webdav", "usdcc"):
    it's offered where one of the context's servers is one of them; none for every server.
    ``applies(ctx)`` leaves it out of a menu when false; it's asked each time a menu opens, so it
    must not wait for a server. "Group/Action" makes a submenu. Adding one with the same ``id``
    again replaces it."""
    _native.server_action_add(id, label, [str(scheme) for scheme in schemes], run, applies)
    _plugins.note("Asset server action", label)
    _plugins.track(lambda: remove_server_action(id))


def remove_server_action(id: str) -> bool:
    """Takes out a command added with ``add_server_action()``; False when there's none with that id."""
    return bool(_native.server_action_remove(id))


def server_actions() -> builtins.list[ServerAction]:
    """The server commands plugins and scripts added, in menu order."""
    return [ServerAction(id, label, tuple(schemes)) for id, label, schemes in _native.server_actions()]


def server_context(environment: str | None = None, server: str | None = None) -> ServerContext:
    """A server command's context from the configuration in use: of `server` alone, as its row in
    the Asset Servers editor has it, else of `environment` (by default the one stages open in),
    as the status bar's menu has it. ValueError when there's no such server or environment."""
    if server is not None:
        return _native.server_context_for_server(server)
    return _native.server_context_for_environment(environment)


def applicable_server_actions(context: ServerContext) -> builtins.list[tuple[str, str]]:
    """What a menu for `context` would show: (id, label)."""
    return [tuple(entry) for entry in _native.server_actions_applicable(context)]


def run_server_action(id: str, context: ServerContext) -> None:
    """Runs the server command `id` on `context`, as its menu entry does. What it raised is a
    RuntimeError with its message."""
    error = _native.server_action_run(id, context)
    if error is not None:
        raise RuntimeError(error)


def path_context(path: str) -> PathContext:
    """A context of `path` alone, as the Open dialog has it: no stage, nothing to rewrite."""
    return _native.asset_path_context_for_path(path)


def attribute_path_context(stage: Usd.Stage, attribute: str, time: float | None = None) -> PathContext:
    """A context of the asset attribute at `attribute` ("/World/Tex.inputs:file"): its value at
    `time` (by default its default value), written where its strongest spec has it, which
    ``replace_path()`` rewrites. ValueError when there's no such attribute."""
    return _native.asset_path_context_for_attribute(stage, attribute, time)


def applicable_path_actions(
        context: PathContext | Iterable[PathContext]) -> builtins.list[tuple[str, str, str | None]]:
    """What a menu for `context` would show: (id, label, why it's greyed out or None). For a list
    of contexts, the commands every one of them has, greyed when one of them is ("wood.png: Not
    a USD layer")."""
    if isinstance(context, PathContext):
        return [tuple(entry) for entry in _native.asset_path_actions_applicable(context)]
    return [tuple(entry) for entry in _native.asset_path_actions_applicable_many([*context])]


def run_path_action(id: str, context: PathContext | Iterable[PathContext]) -> None:
    """Runs the command `id` on `context`, as its menu entry does but without asking its question.
    For a list of contexts: its ``run_many`` once, else ``run`` on each, stopping at the first
    that raises. What it raised is a RuntimeError with its message."""
    if isinstance(context, PathContext):
        error = _native.asset_path_action_run(id, context)
    else:
        error = _native.asset_path_action_run_many(id, [*context])
    if error is not None:
        raise RuntimeError(error)
