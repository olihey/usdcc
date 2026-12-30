"""usdcc.usd: the app's stages, selection and undo history (docs/done/SCRIPTING.md section 4).

Inside usdcc, this works on the running app: stages come back as pxr
``Usd.Stage`` objects, so a script uses OpenUSD's own Python API on them, and
the Outliner, Viewport and Edit > Undo see every change::

    from pxr import Sdf
    import usdcc.usd

    stage = usdcc.usd.open_stage("C:/shots/a.usda")   # like File > Open Stage
                                                      # (or current_stage())
    cube = stage.DefinePrim("/World/Cube", "Cube")
    usdcc.usd.select([cube])

    with usdcc.usd.edit("Resize cube"):               # one undo step
        cube.GetAttribute("size").Set(2.0)

A script run from the app is one undo step already; ``edit()`` is for code
that isn't (startup scripts, plugins) or wants a named step of its own.

In a plain python there is no app: ``StageManager`` is a stage manager of your
own (from usdcc/_usd.pyd), and the module-level functions below raise
RuntimeError.
"""

from __future__ import annotations

from contextlib import contextmanager
from typing import TYPE_CHECKING, Any

from pxr import Usd, UsdUtils

from usdcc import _plugins

if TYPE_CHECKING:
    from collections.abc import Iterable, Iterator
    import os
    from _usdcc_app import StageManager as StageManager
    from _usdcc_app import UndoManager as UndoManager
    from pxr import Sdf

try:
    import _usdcc_app as _native  # compiled into the app

    EMBEDDED = True
except ImportError:
    EMBEDDED = False
    # _usd.pyd needs OpenUSD's DLLs, which Python 3.8+ only finds in folders
    # added with os.add_dll_directory; pxr's own import helper adds the PATH
    # folders for the duration of the import.
    from pxr import Tf as _Tf

    _wrapper = getattr(_Tf, "WindowsImportWrapper", None)
    if _wrapper is not None:
        with _wrapper():
            from usdcc import _usd as _native
    else:
        from usdcc import _usd as _native

if not TYPE_CHECKING:
    StageManager = _native.StageManager
    if EMBEDDED:
        UndoManager = _native.UndoManager


def _app():
    if not EMBEDDED:
        raise RuntimeError("this needs the running usdcc app; in a plain python, create a usdcc.usd.StageManager()")
    return _native


def stage_manager() -> StageManager:
    """The app's StageManager."""
    return _app().stage_manager()


def undo_manager() -> UndoManager:
    """The app's UndoManager."""
    return _app().undo_manager()


def _stage(cache_id: int) -> Usd.Stage | None:
    if cache_id < 0:
        return None
    return UsdUtils.StageCache.Get().Find(Usd.StageCache.Id.FromLongInt(cache_id))


def stage_id(stage: Usd.Stage) -> int:
    """The id the app knows `stage` by (its UsdUtils.StageCache id)."""
    cache_id = UsdUtils.StageCache.Get().GetId(stage)
    if not cache_id.IsValid():
        raise ValueError("this stage isn't open in usdcc (it isn't in UsdUtils.StageCache)")
    return cache_id.ToLongInt()


def stages() -> list[Usd.Stage]:
    """Every open stage, in the order they were opened."""
    return [_stage(cache_id) for cache_id in stage_manager().stage_cache_ids()]


def current_stage() -> Usd.Stage | None:
    """The current stage, or None if no stage is open: the stage of the view
    panel last focused (or the one set_current_stage() set since)."""
    return _stage(stage_manager().current_stage_cache_id())


def set_current_stage(stage: Usd.Stage) -> None:
    stage_manager().set_current_stage(stage_id(stage))


def open_stage(path: str | os.PathLike[str]) -> Usd.Stage:
    """Opens `path` in the app, like File > Open Stage. As there, a file that
    is already open is opened again, as a second stage on the same layers;
    use stages() or current_stage() to work on an open one."""
    cache_id = stage_manager().open_stage(str(path))
    if cache_id < 0:
        raise RuntimeError(f"could not open {path} (the Log panel says why)")
    return _stage(cache_id)


def close_stage(stage: Usd.Stage) -> None:
    """Closes `stage` in the app, with every panel showing it."""
    stage_manager().close_stage(stage_id(stage))


def _resolve(stage: Usd.Stage | None) -> Usd.Stage:
    stage = stage if stage is not None else current_stage()
    if stage is None:
        raise RuntimeError("no stage is open")
    return stage


def _path_string(item):
    get_path = getattr(item, "GetPath", None)  # a prim or property
    return str(get_path() if get_path else item)


def selected_paths(stage: Usd.Stage | None = None) -> list[Sdf.Path]:
    """The selected prims' paths (Sdf.Path) on `stage` (default: the current stage)."""
    from pxr import Sdf

    stage = _resolve(stage)
    return [Sdf.Path(path) for path in stage_manager().selected_paths(stage_id(stage))]


def select(items: Iterable[Usd.Prim | Sdf.Path | str], stage: Usd.Stage | None = None) -> None:
    """Selects prims, given as prims, Sdf.Paths or path strings, on `stage`
    (default: the current stage). The Outliner and the Viewport follow."""
    stage = _resolve(stage)
    stage_manager().set_selected_paths(stage_id(stage), [_path_string(item) for item in items])


def import_asset(
    path: str | os.PathLike[str],
    parent: Usd.Prim | Sdf.Path | str | None = None,
    stage: Usd.Stage | None = None,
    *,
    mode: str | None = None,
    materials: str | None = None,
    emission: str | None = None,
    fix_units: bool = True,
    payload: bool = False,
    folder: str | os.PathLike[str] | None = None,
    existing: str = "keep_both",
) -> dict[str, Any]:
    """Brings a glTF, OBJ, PLY, STL or USD file into `stage` (default: the current
    stage), like File > Import... (docs/done/MESH_IMPORT.md section 10), as one undo step.

    `parent` is where the new prim goes; by default the one selected prim, else the
    stage's default prim, else the root. `mode` is "convert" (write .usdc and its
    textures beside the stage, and reference that), "reference" (the file itself) or
    "copy" (build its meshes and materials in the layer being edited, with no .usdc:
    only its textures are written, and "asset_path" and "layer" come back empty);
    `materials` is "both", "preview" or "materialx"; `emission`, for glTF and OBJ, is
    "file" (Adobe's 1000 nits divided back to 1, as the file shows it) or "physical";
    all three default to Settings > Import. `folder` is where a conversion goes (default: imported/<name>/ beside the
    layer being edited); `existing` says what to do when it's there already:
    "keep_both", "replace" or "fail". A copy needs `folder` only for a file with
    textures. A USD file is always just referenced.

    Returns {"prim", "asset_path", "layer", "textures", "correction", "emission_scaled",
    "warnings"};
    raises ValueError with the reason when it can't."""
    stage = _resolve(stage)
    cache_id = stage_id(stage)
    selection = [] if parent is not None else [str(p) for p in stage_manager().selected_paths(cache_id)]
    return undo_manager().import_asset(
        cache_id,
        str(path),
        _path_string(parent) if parent is not None else "",
        selection,
        mode or "",
        materials or "",
        emission or "",
        fix_units,
        payload,
        str(folder) if folder is not None else "",
        existing,
    )


def package_stage(
    destination: str | os.PathLike[str],
    stage: Usd.Stage | None = None,
    *,
    layout: str = "stage_on_top",
    name_it_stage: bool = False,
    hide_original_paths: bool = False,
    stop_on_missing: bool = False,
    package_root: str | os.PathLike[str] | None = None,
    overwrite: bool = False,
    container: str | None = None,
    content: str = "as_authored",
) -> dict[str, Any]:
    """Writes `stage` (default: the current stage) and every file it uses into the folder
    `destination`, on disk or on a server ("webdav://nas/deliveries/sh010"), like
    File > Package Stage... (docs/in-progress/STAGE_PACKAGE.md). Unsaved edits are packaged as they
    are in memory.

    `container` is "folder", "zip" or "usdz"; left out, a `destination` ending in
    ".usdz" is written as one .usdz file, one ending in ".zip" as one .zip file and any
    other as a folder. A .usdz always has the stage on top, holds 4 GB at most, and has
    no package.json; files of a type it isn't meant to hold are written and named in
    "warnings". A .zip is the folder in one file, to be unpacked before it opens.

    `content` is "as_authored" (the layers as they are) or "flattened": the stage as it
    is composed now in one .usdc, on top of the files it uses, without the variants
    that aren't chosen and the payloads that aren't loaded.

    `layout` is "stage_on_top" (the root layer on top, everything else under
    resources/) or "project" (every file where it is below the package root).
    `name_it_stage` names the root layer stage.usd; `hide_original_paths` puts files
    from outside the package root into _external/0/, _external/1/... instead of
    folders named after where they were. A missing file is listed and skipped unless
    `stop_on_missing`. `package_root` is a folder above the one found; `destination`
    is replaced only when `overwrite`.

    Returns {"folder", "stage", "files", "bytes", "missing", "warnings", "problems"},
    where "folder" is the package (the .usdz, for one), "stage" what opens it, and
    "problems" what doesn't resolve when the package is opened from inside itself
    (empty when all does); raises ValueError with the reason when it can't."""
    if container is None:
        name = str(destination).lower()
        container = "usdz" if name.endswith(".usdz") else "zip" if name.endswith(".zip") else "folder"
    return _app().package_stage(
        stage_id(_resolve(stage)),
        str(destination),
        layout,
        name_it_stage,
        hide_original_paths,
        stop_on_missing,
        str(package_root) if package_root is not None else "",
        overwrite,
        container,
        content,
    )


def current_time(stage: Usd.Stage | None = None) -> float:
    """The time code `stage` (default: the current stage) is shown at: where the
    timeline's playhead is, and what the viewport and the panels read values at.
    Use it as ``attribute.Get(usdcc.usd.current_time())``."""
    return stage_manager().time(stage_id(_resolve(stage)))


def set_current_time(time: float, stage: Usd.Stage | None = None) -> None:
    """Shows `stage` (default: the current stage) at the time code `time`, as
    scrubbing the timeline does. Not an undo step: nothing in the stage changes."""
    stage_manager().set_time(stage_id(_resolve(stage)), float(time))


def _attribute_on_stage(attribute, stage):
    # A Usd.Attribute, or an attribute path on `stage` (default: the current stage).
    if isinstance(attribute, Usd.Attribute):
        return attribute.GetStage(), str(attribute.GetPath())
    return _resolve(stage), str(attribute)


def set_key(attribute: Usd.Attribute | Sdf.Path | str, time: float | None = None, stage: Usd.Stage | None = None) -> bool:
    """Sets a key on `attribute` (a Usd.Attribute, or an attribute path on `stage`) at
    `time` (default: the time shown), with the value it has there (docs/done/ANIMATION.md
    phase 2). Animation from a weaker layer is copied into the edit target first. True
    if it set one."""
    usd_stage, path = _attribute_on_stage(attribute, stage)
    at = current_time(usd_stage) if time is None else float(time)
    return stage_manager().set_key(stage_id(usd_stage), path, at)


def remove_key(attribute: Usd.Attribute | Sdf.Path | str, time: float | None = None, stage: Usd.Stage | None = None) -> bool:
    """Removes the key of `attribute` at `time` (default: the time shown). The last one
    gone, the attribute keeps the value it had there. False if there was none."""
    usd_stage, path = _attribute_on_stage(attribute, stage)
    at = current_time(usd_stage) if time is None else float(time)
    return stage_manager().remove_key(stage_id(usd_stage), path, at)


def remove_animation(attribute: Usd.Attribute | Sdf.Path | str, time: float | None = None, stage: Usd.Stage | None = None) -> bool:
    """Removes the animation the edit target holds for `attribute`: the value at `time`
    (default: the time shown) stays, as its default. False when the animation comes from
    another layer."""
    usd_stage, path = _attribute_on_stage(attribute, stage)
    at = current_time(usd_stage) if time is None else float(time)
    return stage_manager().remove_animation(stage_id(usd_stage), path, at)


def key_times(items: Usd.Attribute | Usd.Prim | Sdf.Path | str | Iterable[Usd.Attribute | Usd.Prim | Sdf.Path | str], stage: Usd.Stage | None = None) -> list[float]:
    """The key times of `items`, sorted, each once: Usd.Attributes and Usd.Prims (all of a
    prim's animated attributes), or their paths on `stage` (default: the current stage)."""
    usd_stage = None
    paths = []
    for item in items if isinstance(items, (list, tuple)) else [items]:
        if isinstance(item, (Usd.Attribute, Usd.Prim)):
            usd_stage = usd_stage or item.GetStage()
            paths.append(str(item.GetPath()))
        else:
            paths.append(str(item))
    usd_stage = usd_stage or _resolve(stage)
    return list(stage_manager().key_times(stage_id(usd_stage), paths))


def auto_key() -> bool:
    """Whether auto-key is on: an edit to an attribute that isn't animated then sets a key
    at the time shown rather than its value for all times. App-wide, off at start."""
    return _native.auto_key()


def set_auto_key(on: bool) -> None:
    """Turns auto-key on or off, as the timeline's Auto button does."""
    _native.set_auto_key(bool(on))


def time_range(stage: Usd.Stage | None = None) -> tuple[float, float]:
    """``(start, end)``: the start and end time codes of `stage` (default: the
    current stage), or ``(0.0, 100.0)`` when it doesn't have both."""
    return stage_manager().time_range(stage_id(_resolve(stage)))


def playback_range(stage: Usd.Stage | None = None) -> tuple[float, float]:
    """``(start, end)``: the range the timeline shows and plays for `stage`
    (default: the current stage). The stage's own, until one is set."""
    return stage_manager().playback_range(stage_id(_resolve(stage)))


def set_playback_range(start: float | None, end: float | None, stage: Usd.Stage | None = None) -> None:
    """Makes the timeline show and play ``start`` to ``end`` for `stage` (default:
    the current stage). Kept with the session, not written to the stage. With both
    None, goes back to the stage's own range."""
    cache_id = stage_id(_resolve(stage))
    if start is None and end is None:
        stage_manager().clear_playback_range(cache_id)
    else:
        stage_manager().set_playback_range(cache_id, float(start), float(end))


def edit_target(stage: Usd.Stage | None = None) -> Sdf.Layer:
    """The layer (Sdf.Layer) edits to `stage` (default: the current stage) go to:
    its edit target, which the Layers panel shows and sets."""
    return _resolve(stage).GetEditTarget().GetLayer()


def set_edit_target(layer: Sdf.Layer | str, stage: Usd.Stage | None = None) -> None:
    """Makes `layer` (an Sdf.Layer or its identifier) the edit target of `stage`
    (default: the current stage), as the Layers panel does. It must be in the
    stage's layer stack, session layers included, and not muted; ValueError
    otherwise. Not an undo step."""
    from pxr import Sdf

    stage = _resolve(stage)
    found = layer if isinstance(layer, Sdf.Layer) else Sdf.Layer.Find(str(layer))
    if not found or not stage.HasLocalLayer(found):
        raise ValueError("not a layer of the stage's layer stack: %r" % (layer,))
    if stage.IsLayerMuted(found.identifier):
        raise ValueError("the layer is muted: %s" % found.identifier)
    stage.SetEditTarget(Usd.EditTarget(found))


def set_relationship_targets(relationship: str, types: Iterable[str] = (), schemas: Iterable[str] = (), severity: str = "block", single: bool = False, reason: str = "") -> None:
    """Says what a relationship expects to target (docs/done/RELATIONSHIPS.md), for the
    Attribute Editor's target dialog. USD doesn't record it, so this is how a plugin
    adds its own. `relationship` is a name, with at most one * for any text; a rule
    for the same one is replaced, so a script can run again, and a built-in rule can
    be overridden. A target is fine if it's one of `types` (or derives from one) or
    has one of `schemas`. With severity "block" others are greyed out, with "warn"
    they can be picked but are marked. `single`: it holds one target. `reason` is the
    tooltip. Takes effect the next time the dialog opens."""
    _native.set_relationship_targets(relationship, list(types), list(schemas), severity, single, reason)
    _plugins.note("Relationship rule", relationship)
    _plugins.track(lambda: remove_relationship_targets(relationship))


def remove_relationship_targets(relationship: str) -> bool:
    """Removes that rule; False if there was none."""
    return _native.remove_relationship_targets(relationship)


def relationship_targets(relationship: str) -> dict[str, Any] | None:
    """The rule (a dict) that applies to a relationship's name, or None."""
    return _native.relationship_targets(relationship)


def relationship_target_rules() -> list[dict[str, Any]]:
    """Every rule (dicts), the built-in ones included."""
    return _native.relationship_target_rules()


def set_create_entry(type: str, category: str = "Plugins", group: int = 0, order: int = 1000) -> None:
    """Says where the Create menu lists a prim type (docs/done/CREATE_MENU.md), which a type
    with no entry finds in Plugins. An entry for the same type is replaced, so a script
    can run again, and a built-in one can be overridden. A new `category` becomes a
    submenu; `group`s in it are separated by a line, `order` sorts within one, then
    the name. Either spelling of a versioned type names its family. A type USD doesn't
    know is left out until its plugin has loaded. Takes effect the next time the menu
    opens."""
    _native.set_create_entry(type, category, group, order)
    _plugins.note("Create menu entry", type)
    _plugins.track(lambda: remove_create_entry(type))


def hide_create_entry(type: str) -> None:
    """Leaves a prim type out of the Create menu."""
    _native.hide_create_entry(type)
    _plugins.track(lambda: remove_create_entry(type))


def remove_create_entry(type: str) -> bool:
    """Forgets that entry, so the type goes to Plugins; False if there was none."""
    return _native.remove_create_entry(type)


def create_entries() -> list[dict[str, Any]]:
    """What the Create menu lists now (dicts), in its order, leaving out Prim (no type)."""
    return _native.create_entries()


def schemas() -> list[dict[str, Any]]:
    """Every schema USD has registered (dicts, by name), as the Schemas panel shows
    them (docs/done/SCHEMAS.md §4): its kind ("Prim type", "API", ...), plugin, whether
    it's codeless, what it inherits, its built-in and auto-applied APIs, and its
    properties, each with type, fallback, allowed tokens, documentation and the
    schema that declares it."""
    return _native.schemas()


def schema(name: str) -> dict[str, Any] | None:
    """One schema as schemas() describes it ("Mesh", or "CollectionAPI:ferns" for
    CollectionAPI), or None if USD doesn't know it."""
    return _native.schema(name)


@contextmanager
def edit(description: str, stage: Usd.Stage | None = None) -> Iterator[Usd.Stage]:
    """Makes everything done to `stage` (default: the current stage) inside the
    block one undo step named `description`. Nests: inside a script run, or
    another edit(), it becomes part of the outer step. Changes made before an
    exception stay, as the step."""
    stage = _resolve(stage)
    cache_id = stage_id(stage)
    undo_manager().begin_edit(cache_id, description)
    try:
        yield stage
    finally:
        undo_manager().end_edit(cache_id)


def undo(stage: Usd.Stage | None = None) -> None:
    """Edit > Undo on `stage` (default: the current stage)."""
    undo_manager().undo(stage_id(_resolve(stage)))


def redo(stage: Usd.Stage | None = None) -> None:
    """Edit > Redo on `stage` (default: the current stage)."""
    undo_manager().redo(stage_id(_resolve(stage)))


def can_undo(stage: Usd.Stage | None = None) -> bool:
    return undo_manager().can_undo(stage_id(_resolve(stage)))


def can_redo(stage: Usd.Stage | None = None) -> bool:
    return undo_manager().can_redo(stage_id(_resolve(stage)))


def undo_text(stage: Usd.Stage | None = None) -> str:
    """What Undo would revert on `stage`, e.g. "Run shot_setup.py" ('' if nothing)."""
    return undo_manager().undo_text(stage_id(_resolve(stage)))


def redo_text(stage: Usd.Stage | None = None) -> str:
    """What Redo would bring back on `stage` ('' if nothing)."""
    return undo_manager().redo_text(stage_id(_resolve(stage)))


def diff_stages(
    a: Usd.Stage,
    b: Usd.Stage,
    layers: bool = False,
    tolerance: float = 0.0,
    instances: bool = False,
    root: Sdf.Path | str | None = None,
) -> list[dict[str, Any]]:
    """What is different between two stages, as the Stage Diff panel and ``usdcc_node diff``
    find it (docs/in-progress/STAGE_DIFF.md): one dict per change, as ``usdcc_node diff --json``
    writes it without its "event"::

        {"change": "changed", "path": "/World/Cube.size", "field": "default",
         "type": "double", "old": "1", "new": "2"}

    Values are their USDA text. `layers` compares the root layers' specs instead of the
    composed stages; `tolerance` makes floating-point values that close equal; `instances`
    also compares what's inside instances; `root` compares only that prim and what's below it.
    Any two stages, open in the app or not. Don't edit them from another thread meanwhile."""
    import json

    lines = _native.stage_diff(a, b, bool(layers), float(tolerance), bool(instances), str(root) if root else "")
    changes = []
    for line in lines[:-1]:
        change = json.loads(line)
        del change["event"]
        changes.append(change)
    return changes


def audio_tracks(stage: Usd.Stage | None = None) -> list[dict[str, Any]]:
    """The sounds of `stage` (default: the current stage) and when each plays
    (docs/in-progress/AUDIO.md section 2): one dict per SpatialAudio prim that is active, loaded
    and names a file, those inside instances once for each instance::

        {"prim": "/World/Music", "path": "./song.mp3", "file": "/shots/song.mp3",
         "start": 1.0, "end": None, "loops": False, "media_offset": 0.0,
         "spatial": False, "gain": [1.0]}

    "file" is where "path" resolves to, "" when it doesn't. "start" and "end" are time codes
    of the stage, with layer offsets applied; an "end" of None is the end of the file.
    "media_offset" is in seconds. "gain" has one number, or, where it's animated, one for
    each whole frame of the playback range, which for a stage that isn't open in usdcc is
    its own range. Any stage, open in the app or not."""
    stage = _resolve(stage)
    played = None
    if EMBEDDED:
        cache_id = UsdUtils.StageCache.Get().GetId(stage)
        if cache_id.IsValid() and cache_id.ToLongInt() in stage_manager().stage_cache_ids():
            played = playback_range(stage)
    return _native.audio_tracks(stage, played)


def remove_outlines(stage: Usd.Stage | None = None) -> dict[str, Any]:
    """Takes the outlines drawn as an inverted hull out of `stage` (default: the current
    stage), on its edit target (docs/done/OUTLINE_HULLS.md): copies of a model that are a
    little bigger and inside out, which show as a rim when back faces are culled. They are
    found by their shape. A mesh that is all outline is deactivated, another loses those
    faces::

        {"deactivated": ["/World/Hair_line"], "cut": {"/World/Body": 5120},
         "skipped": {"/World/Hat": "Its faces are animated."}, "instances": 0}

    "cut" has how many faces went, "skipped" why a mesh was left alone, and "instances" how
    many instances there are, which aren't searched. Any stage, open in the app or not."""
    return _native.remove_outlines(_resolve(stage))
