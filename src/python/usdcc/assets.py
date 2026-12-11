"""usdcc.assets: USD assets on servers (docs/REMOTE_ASSETS.md section 10).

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
"""

from __future__ import annotations

from dataclasses import dataclass
from typing import TYPE_CHECKING, Any, NoReturn

from usdcc.usd import _native

if TYPE_CHECKING:
    import builtins
    from collections.abc import Iterable

    from pxr import Ar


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


# ---- Commands where usdcc shows an asset path (docs/ASSET_PATH_ACTIONS.md section 5) -------


@dataclass(frozen=True)
class PathSite:
    """Where an asset path is written, which is what ``PathContext.replace_path()`` rewrites.

    ``kind`` is "attribute" (an asset value: ``prim``, ``property``), "sublayer" (an entry of
    ``layer``'s sublayer list), "reference" or "payload" (of ``prim``, in ``layer``),
    "dependency" (a file of the Dependencies panel: every place in ``layers`` that names it),
    "item" (the Open dialog: no stage) or "none" (shown only, such as a root layer)."""

    kind: str
    layer: str
    layers: tuple[str, ...]
    prim: str
    property: str


class PathContext:
    """What a command on an asset path is given: the path and where it is written.

    ``asset_path`` as written; ``resolved_path`` what it resolves to, as usdcc shows it (empty
    when that isn't known yet: a menu never waits for a server); ``scheme`` ("webdav", "s3",
    "https"; "file" for a path on disk); ``environment``; ``origin`` (the server that answered);
    ``name`` (the file's name); ``stage`` (a Usd.Stage, None in the Open dialog); ``site``.
    ``pin`` and ``revision`` are empty until protocols say how they pin a path (phase 3)."""

    def __init__(self, native: Any) -> None:
        self._native = native
        self.asset_path: str = native.asset_path
        self.resolved_path: str = native.resolved_path
        self.scheme: str = native.scheme
        self.environment: str = native.environment
        self.origin: str = native.origin
        self.name: str = native.name
        self.site = PathSite(native.site_kind, native.site_layer, tuple(native.site_layers), native.site_prim,
                             native.site_property)
        self.pin = ""
        self.revision = ""

    @property
    def stage(self) -> Any:
        from usdcc import usd

        return usd._stage(self._native.stage_id)

    @property
    def can_replace(self) -> bool:
        """Whether ``replace_path()`` can write here: not in the Open dialog, a root layer, or a
        layer that can't be edited."""
        return bool(self._native.can_replace)

    def replace_path(self, path: str) -> bool:
        """Writes `path` where this one is written: the attribute's value, the sublayer's entry,
        the reference's or payload's asset, every place that names a dependency. Inside the
        command's run it's part of its undo step; later (from a callback) a step of its own.
        False when it can't be rewritten here."""
        return bool(self._native.replace_path(str(path)))

    def __repr__(self) -> str:
        return f"PathContext({self.asset_path!r}, scheme={self.scheme!r}, site={self.site.kind!r})"


def _app_native() -> Any:
    try:
        import _usdcc_app  # compiled into the app
    except ImportError:
        raise RuntimeError("asset path commands are the app's: this isn't running in usdcc") from None
    return _usdcc_app


def add_path_action(id: str, label: str, run: Any, applies: Any = None, disabled: Any = None,
                    schemes: Iterable[str] | None = None, confirm: str = "") -> None:
    """Adds a command where usdcc shows an asset path: the asset field's menu (Attribute and
    Material Editors), a layer's menu in the Layer Editor, a file's in Dependencies, a
    reference's or payload's in the Composition section, an item's in the Open dialog.
    "Group/Action" in ``label`` makes a submenu; adding an ``id`` again replaces it.

    ``run(ctx)`` gets a ``PathContext``; what it changes in the stage, ``ctx.replace_path()``
    included, is one undo step. An exception is a toast, and logged with its traceback.
    ``applies(ctx)`` says whether it's in the menu and ``disabled(ctx)`` returns None, or why
    it's greyed out. Both run while the menu is built: they must not wait for a server.
    ``schemes`` limits it to paths of those schemes ("webdav", "file", ...). ``confirm`` is
    asked first: {name}, {path}, {resolved}, {scheme} and {environment} are the context's.

    Registered from a plugin's ``activate()``, it is taken back when the plugin reloads."""
    import logging
    import traceback

    from usdcc import _plugins

    native = _app_native()
    plugin = _plugins.current()
    owner = plugin.id if plugin is not None else ""
    owner_name = (getattr(plugin, "name", "") or owner) if plugin is not None else ""
    logger = plugin.log if plugin is not None else logging.getLogger("usdcc.assets")

    def call_run(context: Any) -> str | None:
        try:
            run(PathContext(context))
        except Exception as error:  # noqa: BLE001 - every failure is the command's, and reported
            logger.error("%s failed:\n%s", label.rsplit("/", 1)[-1], traceback.format_exc())
            return str(error) or type(error).__name__
        return None

    def call_disabled(context: Any) -> str | None:
        reason = disabled(PathContext(context))
        return None if reason is None else str(reason)

    native.add_asset_path_action(
        id, label, call_run,
        None if applies is None else lambda context: bool(applies(PathContext(context))),
        None if disabled is None else call_disabled,
        [str(scheme).lower() for scheme in (schemes or ())], str(confirm or ""), owner, owner_name)
    _plugins.note("Asset path action", label)
    _plugins.track(lambda: remove_path_action(id))


def remove_path_action(id: str) -> bool:
    """Removes a command added with ``add_path_action()``. True if there was one."""
    try:
        import _usdcc_app
    except ImportError:
        return False
    return bool(_usdcc_app.remove_asset_path_action(id))
