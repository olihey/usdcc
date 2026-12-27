"""usdcc's own tools for AI clients (docs/in-progress/MCP.md section 5.4): those that read, and
those that edit, which only Full access offers. usdcc.mcp adds them when the server starts. Each
docstring is what a model reads with every conversation: short, and saying what the result is good
for.
"""

from __future__ import annotations

import ast
import difflib
import fnmatch
import importlib.util
import inspect
import json
import linecache
import os
import pkgutil
import sys
import traceback
from typing import Annotated, Any, Literal

from pxr import Sdf, Tf, Usd, UsdGeom

import usdcc
from usdcc import app, log, tools, usd
from usdcc.mcp import Image, ToolError, _MenuAction

StageId = Annotated[int | None, "An open stage's id, from get_app_state; without it, the current stage"]

# How much of an array or a text a value shows, and of python_api's answer there is.
_ARRAY_START = 8
_TEXT_LENGTH = 500
_API_LENGTH = 40_000

# How much of what a script's last expression is there is, and how its code is named in tracebacks.
_VALUE_ITEMS = 1000
_VALUE_LENGTH = 20_000
_CODE_NAME = "<run_python>"

_kept = {}  # the variables of the calls to run_python that keep them


def _stage(id):
    if id is None:
        stage = usd.current_stage()
        if stage is None:
            raise ToolError("no stage is open in usdcc")
        return stage
    for stage in usd.stages():
        if usd.stage_id(stage) == id:
            return stage
    raise ToolError("no open stage has the id %d: get_app_state lists them" % id)


def _prim(stage, path):
    if not Sdf.Path.IsValidPathString(path):
        raise ToolError("not a prim's path: %r" % path)
    prim = stage.GetPrimAtPath(path)
    if not prim:
        raise ToolError("the stage has no prim at %s" % path)
    return prim


def _or_none(function, *arguments):
    """What `function` returns, or None where the app has no such thing."""
    try:
        return function(*arguments)
    except RuntimeError:
        return None


# --- The app -----------------------------------------------------------------


def _described_stage(stage, current):
    root = stage.GetRootLayer()
    return {
        "id": usd.stage_id(stage),
        "name": root.GetDisplayName(),
        "file": root.realPath or root.identifier,
        "current": stage == current,
        "unsaved": any(layer.dirty and layer != stage.GetSessionLayer() for layer in stage.GetUsedLayers()),
        "time": usd.current_time(stage),
        "time_range": list(usd.time_range(stage)),
        "up_axis": str(UsdGeom.GetStageUpAxis(stage)),
        "meters_per_unit": UsdGeom.GetStageMetersPerUnit(stage),
        "selection": [str(path) for path in usd.selected_paths(stage)[:100]],
        "undo": usd.undo_text(stage),
        "redo": usd.redo_text(stage),
    }


def _described_viewport(viewport, active):
    stage = viewport.stage()
    return {
        "id": viewport.id,
        "title": viewport.title(),
        "active": viewport == active,
        "stage": usd.stage_id(stage) if stage else None,
        "camera": viewport.camera,
        "renderer": viewport.renderer(),
        "finished": viewport.is_converged(),
    }


def get_app_state() -> Any:
    """What usdcc has open: the stages with their ids, files, unsaved changes, time and
    selection; the viewports with their cameras and renderers; the panels on screen, the active
    tool, the workspace, and a dialog that is waiting for the user."""
    current = usd.current_stage()
    active = app.active_viewport()
    panels = _or_none(app.panels) or []
    return {
        "version": app.version(),
        "stages": [_described_stage(stage, current) for stage in usd.stages()],
        "viewports": [_described_viewport(viewport, active) for viewport in app.viewports()],
        "panels": [title for _, title, visible in panels if visible],
        "tool": tools.active_tool(),
        "workspace": _or_none(app.current_workspace),
        "playing": bool(_or_none(app.is_playing)),
        "open_dialog": app.open_dialog(),
    }


def get_log(
    after: Annotated[int, "Only records after this sequence number: `last` of an earlier call"] = 0,
    level: Annotated[Literal["trace", "debug", "info", "warning", "error", "fatal"], "This level and those above it"] = "info",
    limit: Annotated[int, "At most this many, the newest"] = 50,
) -> Any:
    """The app's log, oldest first: what usdcc, OpenUSD, Qt and Python scripts said. Ask for
    level "warning" to see what went wrong. `more` says that older ones were left out."""
    records, more = log.records(after, level, max(1, min(limit, 500)))
    for record in records:
        if not record["details"]:
            del record["details"]
        if record["repeated"] == 1:
            del record["repeated"]
    return {"records": records, "last": records[-1]["sequence"] if records else after, "more": more}


def screenshot(
    of: Annotated[Literal["viewport", "window", "panel"], "What to look at"] = "viewport",
    viewport: Annotated[int | None, "A viewport's id, from get_app_state; without it, the active one"] = None,
    panel: Annotated[str | None, "For of=\"panel\": its title, from get_app_state"] = None,
    max_side: Annotated[int, "Scaled down to this many pixels on the longer side"] = 1024,
) -> Any:
    """A picture of a viewport (with its grid and the icons of lights and cameras, without its
    labels), of the whole window, or of one panel. Another window may be in front. For a viewport
    it says whether the renderer had finished: when not, look again."""
    max_side = max(64, min(max_side, 4096))
    if of == "window":
        data, about = app.window_picture(max_side), {}
    elif of == "panel":
        if not panel:
            raise ToolError("of=\"panel\" needs the panel's title in `panel`")
        try:
            data, about = app.panel_picture(panel, max_side), {"panel": panel}
        except ValueError as error:
            shown = [title for _, title, visible in app.panels() if visible]
            raise ToolError("%s. On screen: %s" % (error, ", ".join(shown))) from None
        if data is None:
            raise ToolError("the panel %s is behind another one, or hidden" % panel)
    else:
        chosen = app.active_viewport() if viewport is None else app.Viewport(viewport)
        if chosen is None or not chosen.is_open():
            raise ToolError("no viewport is open" if viewport is None else "no viewport has the id %d" % viewport)
        data = chosen.picture(max_side)
        # Not finished: a renderer still at work, or a window that is covered and so draws nothing.
        about = {"viewport": chosen.id, "renderer": chosen.renderer(), "camera": chosen.camera, "finished": chosen.is_converged()}
    if data is None:
        raise ToolError("there is no picture: nothing has been drawn there yet")
    return [Image(data), about] if about else Image(data)


# --- Values ------------------------------------------------------------------


def _short(value, items=_ARRAY_START, length=_TEXT_LENGTH):
    """A USD value as JSON has it, with only the start of what is long: a list of more than
    `items`, a text of more than `length`."""
    if value is None or isinstance(value, (bool, int, float)):
        return value
    if isinstance(value, str):
        return value if len(value) <= length else value[:length] + "... (%d characters)" % len(value)
    if isinstance(value, Sdf.AssetPath):
        return {"path": value.path, "resolved": value.resolvedPath}
    if isinstance(value, Sdf.TimeCode):
        return value.GetValue()
    if isinstance(value, dict):
        return {str(key): _short(each, items, length) for key, each in value.items()}
    if type(value).__module__.startswith("pxr.Vt") or isinstance(value, (list, tuple)):
        if len(value) <= items:
            return [_short(each, items, length) for each in value]
        return {"count": len(value), "first": [_short(value[i], items, length) for i in range(items)]}
    if type(value).__name__.startswith("Quat"):
        return [value.GetReal(), *value.GetImaginary()]
    if type(value).__name__.startswith("Matrix"):
        return [list(value.GetRow(i)) for i in range(value.dimension[0])]
    if type(value).__name__.startswith("Vec"):
        return list(value)
    return str(value)


def _authored_items(list_op):
    """What a list op of references, payloads or paths says, without how it says it."""
    if list_op is None:
        return []
    return list(list_op.GetAddedOrExplicitItems())


def _arcs(prim):
    """The arcs written on the prim itself, in any layer, the strongest first."""
    arcs = []
    for spec in prim.GetPrimStack():
        layer = spec.layer.GetDisplayName()
        for kind, key in (("reference", "references"), ("payload", "payload")):
            for item in _authored_items(spec.GetInfo(key) if spec.HasInfo(key) else None):
                arcs.append({"arc": kind, "asset": item.assetPath, "prim": str(item.primPath) or None, "layer": layer})
        for kind, key in (("inherit", "inheritPaths"), ("specialize", "specializes")):
            for path in _authored_items(spec.GetInfo(key) if spec.HasInfo(key) else None):
                arcs.append({"arc": kind, "prim": str(path), "layer": layer})
    return arcs


def _described_attribute(attribute, time):
    described = {
        "type": str(attribute.GetTypeName()),
        "value": _short(attribute.Get(time)),
        "authored": attribute.HasAuthoredValue(),
    }
    if samples := attribute.GetNumTimeSamples():
        described["time_samples"] = samples
    if connections := attribute.GetConnections():
        described["connections"] = [str(path) for path in connections]
    return described


def _world_bounds(prim, time):
    if not prim.IsA(UsdGeom.Imageable):
        return None
    cache = UsdGeom.BBoxCache(time, [UsdGeom.Tokens.default_, UsdGeom.Tokens.render, UsdGeom.Tokens.proxy], useExtentsHint=True)
    box = cache.ComputeWorldBound(prim).ComputeAlignedRange()
    if box.IsEmpty():
        return None
    return {"min": list(box.GetMin()), "max": list(box.GetMax()), "size": list(box.GetSize())}


# --- Stages ------------------------------------------------------------------


def _is_named(prim, name):
    return fnmatch.fnmatchcase(prim.GetName().lower(), name.lower() if any(c in name for c in "*?[") else "*%s*" % name.lower())


def _is_of_type(prim, type):
    if prim.GetTypeName() == type:
        return True
    known = Usd.SchemaRegistry.GetTypeFromSchemaTypeName(type)
    return known != Tf.Type.Unknown and prim.IsA(known)


def list_prims(
    root: Annotated[str, "Look under this prim"] = "/",
    depth: Annotated[int | None, "How many levels down; without it 2, or all of them with `type` or `name`"] = None,
    type: Annotated[str, "Only prims of this schema type, or one derived from it: Mesh, Light, Material, Camera"] = "",
    name: Annotated[str, "Only prims with this in their name, in any case; * and ? work"] = "",
    limit: Annotated[int, "At most this many"] = 200,
    offset: Annotated[int, "Skip this many: `next_offset` of the call before"] = 0,
    stage: StageId = None,
) -> Any:
    """The prims of a stage under a path, in the Outliner's order: path, type, kind, and how
    many children each has. Inactive and undefined ones are included, and marked. Use it to find
    prims by type or name, and get_prim for what is in one."""
    opened = _stage(stage)
    top = opened.GetPseudoRoot() if root in ("", "/") else _prim(opened, root)
    if depth is None:
        depth = 1_000_000 if type or name else 2
    limit = max(1, min(limit, 2000))
    offset = max(0, offset)
    level = top.GetPath().pathElementCount
    prims, found, more = [], 0, False
    walk = iter(Usd.PrimRange(top, Usd.PrimAllPrimsPredicate))
    for prim in walk:
        if prim.GetPath().pathElementCount - level >= depth:
            walk.PruneChildren()
        if prim == top or (type and not _is_of_type(prim, type)) or (name and not _is_named(prim, name)):
            continue
        found += 1
        if found <= offset:
            continue
        if len(prims) == limit:
            more = True
            break
        described = {"path": str(prim.GetPath()), "type": str(prim.GetTypeName()), "children": len(prim.GetAllChildrenNames())}
        if kind := Usd.ModelAPI(prim).GetKind():
            described["kind"] = kind
        if not prim.IsActive():
            described["active"] = False
        if not prim.IsDefined():
            described["defined"] = False
        if prim.IsInstance():
            described["instance"] = True
        if prim.HasAuthoredPayloads() and not prim.IsLoaded():
            described["loaded"] = False
        prims.append(described)
    return {"stage": usd.stage_id(opened), "prims": prims, "next_offset": offset + limit if more else None}


def get_prim(
    path: Annotated[str, "The prim's path, such as /World/Cube"],
    fallbacks: Annotated[bool, "Also the values of attributes nothing is written for, which are otherwise only named"] = False,
    time: Annotated[float | None, "A time code; without it, the stage's current time"] = None,
    stage: StageId = None,
) -> Any:
    """Everything about one prim: its type, applied schemas, metadata, attributes with their
    values (long arrays shortened), relationships, variant sets, the references and other arcs
    written on it, the layers with opinions about it, and its world bounds."""
    opened = _stage(stage)
    prim = _prim(opened, path)
    when = Usd.TimeCode(usd.current_time(opened) if time is None else time)
    attributes, unauthored = {}, []
    for attribute in prim.GetAttributes():
        if fallbacks or attribute.HasAuthoredValue() or attribute.HasAuthoredConnections():
            attributes[attribute.GetName()] = _described_attribute(attribute, when)
        else:
            unauthored.append(attribute.GetName())
    variants = prim.GetVariantSets()
    described = {
        "stage": usd.stage_id(opened),
        "path": str(prim.GetPath()),
        "type": str(prim.GetTypeName()),
        "applied_schemas": [str(schema) for schema in prim.GetAppliedSchemas()],
        "specifier": prim.GetSpecifier().displayName,
        "active": prim.IsActive(),
        "loaded": prim.IsLoaded(),
        "instance": prim.IsInstance(),
        "metadata": {
            str(key): _short(value)
            for key, value in prim.GetAllAuthoredMetadata().items()
            if key not in ("specifier", "typeName", "active", "apiSchemas", "references", "payload", "inheritPaths", "specializes", "variantSetNames", "variantSelection")
        },
        "attributes": attributes,
        "relationships": {
            relationship.GetName(): [str(target) for target in relationship.GetTargets()[:100]] for relationship in prim.GetRelationships()
        },
        "variant_sets": {
            name: {"selection": variants.GetVariantSelection(name), "variants": list(variants.GetVariantSet(name).GetVariantNames())}
            for name in variants.GetNames()
        },
        "arcs": _arcs(prim),
        "layers": [spec.layer.GetDisplayName() for spec in prim.GetPrimStack()],
        "children": [str(child) for child in prim.GetAllChildrenNames()[:200]],
        "world_bounds": _world_bounds(prim, when),
    }
    if unauthored:
        described["unauthored_attributes"] = unauthored
    if prim.IsA(UsdGeom.Imageable):
        described["visibility"] = str(UsdGeom.Imageable(prim).ComputeVisibility(when))
        described["purpose"] = str(UsdGeom.Imageable(prim).ComputePurpose())
    return described


def get_layers(stage: StageId = None) -> Any:
    """A stage's layer stack, the strongest layer first, and which of them edits go to; then
    the other files it uses, through references and payloads, that have unsaved changes."""
    opened = _stage(stage)
    target = opened.GetEditTarget().GetLayer()
    session = opened.GetSessionLayer()
    stack = opened.GetLayerStack(True)
    described = [
        {
            "name": layer.GetDisplayName(),
            "identifier": layer.identifier,
            "role": "session" if layer == session else "root" if layer == opened.GetRootLayer() else "sublayer",
            "edit_target": layer == target,
            "unsaved": layer.dirty,
            "editable": layer.permissionToEdit,
            "sublayers": list(layer.subLayerPaths),
        }
        for layer in stack
    ]
    others = [layer for layer in opened.GetUsedLayers() if layer not in stack]
    return {
        "stage": usd.stage_id(opened),
        "layers": described,
        "muted": list(opened.GetMutedLayers()),
        "other_layers": len(others),
        "other_unsaved": [layer.identifier for layer in others if layer.dirty],
    }


def validate_stage(
    prims: Annotated[list[str] | None, "Only these prims' paths and what is under them; without it, the whole stage"] = None,
    profile: Annotated[str, "A profile of the Validation panel, such as \"General\"; without it, the chosen one"] = "",
    severity: Annotated[Literal["error", "warning", "info"], "This severity and worse ones"] = "info",
    rule: Annotated[str, "Only findings of rules with this in their name"] = "",
    limit: Annotated[int, "At most this many findings"] = 50,
    offset: Annotated[int, "Skip this many: `next_offset` of the call before"] = 0,
    stage: StageId = None,
) -> Any:
    """Checks a stage with OpenUSD's validators and the user's own rules: how many findings each
    rule has, and the findings, errors first, with the paths they are at. Use it to check your
    own edits. It changes nothing."""
    from usdcc import validation

    opened = _stage(stage)
    if profile and profile not in validation.profiles():
        raise ToolError("there is no profile %s. There are: %s" % (profile, ", ".join(validation.profiles())))
    for path in prims or []:
        _prim(opened, path)
    severities = ("error", "warning", "info")
    counted = severities[: severities.index(severity) + 1]
    found = validation.run(opened, prims, profile or None)
    shown = [each for each in found if not each.ignored and each.severity in counted and rule.lower() in each.rule.lower()]
    rules = {}
    for each in shown:
        rules[each.rule] = rules.get(each.rule, 0) + 1
    limit = max(1, min(limit, 500))
    offset = max(0, offset)
    return {
        "stage": usd.stage_id(opened),
        "counts": {name: sum(each.severity == name for each in shown) for name in counted},
        "ignored": sum(each.ignored for each in found),
        "rules": rules,
        "findings": [
            {
                "severity": each.severity,
                "rule": each.rule,
                "name": each.name,
                "message": _short(each.message),
                "at": [str(path) if not layer else "%s in %s" % (path, layer) for path, layer in each.sites[:10]],
            }
            for each in shown[offset : offset + limit]
        ],
        "next_offset": offset + limit if offset + limit < len(shown) else None,
    }


# --- The main menu -----------------------------------------------------------


def list_actions(search: Annotated[str, "Only entries with this in their path: \"mesh\""] = "") -> Any:
    """The main menu's entries, by path, as they are at this moment: greyed out ones have
    `enabled` false, and ones that can be ticked have `checked`. One that ends in "..." or "…"
    opens a dialog. What a plugin added is here too."""
    found = []
    for entry in app.menu_actions():
        if search.lower() not in entry["path"].lower():
            continue
        shown = {"path": entry["path"]}
        if not entry["enabled"]:
            shown["enabled"] = False
        if entry["checked"] is not None:
            shown["checked"] = entry["checked"]
        found.append(shown)
    return {"actions": found}


# --- usdcc's Python ----------------------------------------------------------


def _signature(name, function):
    try:
        return "def %s%s" % (name, inspect.signature(function))
    except (TypeError, ValueError):  # compiled in, without one
        return "def %s(...)" % name


def _documented(name, value, indent=""):
    text = inspect.getdoc(value) or ""
    lines = [indent + "    " + line if line else "" for line in text.splitlines()]
    if not inspect.isclass(value):
        return "\n".join([indent + _signature(name, value), *lines])
    parts = ["\n".join([indent + "class %s" % name, *lines])]
    for member, each in vars(value).items():
        if member.startswith("_"):
            continue
        if isinstance(each, property):
            doc = (inspect.getdoc(each) or "").splitlines()
            parts.append("\n".join([indent + "    %s (property)" % member, *[indent + "        " + line for line in doc]]))
        elif callable(getattr(value, member)):
            parts.append(_documented(member, getattr(value, member), indent + "    "))
    return "\n\n".join(parts)


def _public(module):
    for name, value in vars(module).items():
        if not name.startswith("_") and (inspect.isfunction(value) or inspect.isclass(value)) and value.__module__ == module.__name__:
            yield name, value


def _module_names():
    return sorted(each.name for each in pkgutil.iter_modules(usdcc.__path__) if not each.name.startswith("_"))


def python_api(
    module: Annotated[str, "A module of usdcc, such as \"usd\" or \"app\"; without it, what modules there are"] = "",
    name: Annotated[str, "Only this function or class of it"] = "",
) -> Any:
    """The functions of usdcc's own Python API, with signatures and docstrings, as this build
    has them: for writing a script or a plugin for usdcc. `pxr` is there too in the app, and isn't
    described here."""
    module = module.removeprefix("usdcc.")
    names = _module_names()
    if module and module not in names:
        raise ToolError("usdcc has no module %s. It has: %s" % (module, ", ".join(names)))
    if not module:
        lines = []
        for each in names:
            spec = importlib.util.find_spec("usdcc." + each)
            source = spec.loader.get_source(spec.name) if hasattr(spec.loader, "get_source") else None
            first = (source or "").removeprefix('"""').split("\n", 1)[0] if (source or "").startswith('"""') else ""
            lines.append(first.rstrip('"') or "usdcc." + each)
        return "\n".join(lines)
    try:
        found = importlib.import_module("usdcc." + module)
    except ImportError as error:
        raise ToolError("usdcc.%s can't be used here: %s" % (module, error)) from None
    public = dict(_public(found))
    if name:
        if name not in public:
            raise ToolError("usdcc.%s has no %s. It has: %s" % (module, name, ", ".join(public)))
        return _documented(name, public[name])
    text = "\n\n".join([inspect.getdoc(found) or "", *[_documented(each, value) for each, value in public.items()]])
    if len(text) > _API_LENGTH:
        listed = "\n".join(_signature(each, value) if not inspect.isclass(value) else "class %s" % each for each, value in public.items())
        return "%s\n\nToo long to show whole. Ask for one with `name`:\n\n%s" % (inspect.getdoc(found) or "", listed)
    return text


# --- Editing: Full access only -----------------------------------------------


def forget_variables():
    """Lets go of what the calls to run_python kept."""
    _kept.clear()


def run_python(
    code: Annotated[str, "The script. What its last line is worth, when it is an expression, comes back"],
    description: Annotated[str, "What it does, in a few words, for the user's Edit > Undo: \"Scale the cube\""] = "",
    timeout_s: Annotated[int, "Stopped after this many seconds, up to 3600"] = 60,
    keep_variables: Annotated[bool, "Start with the variables of earlier calls that kept theirs, and keep these"] = False,
) -> Any:
    """Runs Python in usdcc, on its main thread. `usdcc.usd.current_stage()` is the user's
    stage, a pxr.Usd.Stage, and python_api describes the rest of `usdcc`. All it changes in the open
    stages is one undo step; what it does to files is not. Returns what it printed and logged, the
    value of the last expression, and the traceback if it raises: what it changed until then stays,
    as a step to undo. The user waits meanwhile, so keep it short, and open no dialog."""
    names = _kept if keep_variables else {}
    names.setdefault("__name__", "__main__")
    # So that a traceback has the lines of the code.
    linecache.cache[_CODE_NAME] = (len(code), None, code.splitlines(keepends=True), _CODE_NAME)
    value = None
    try:
        body = ast.parse(code, _CODE_NAME)
        last = ast.Expression(body.body.pop().value) if body.body and isinstance(body.body[-1], ast.Expr) else None
        exec(compile(body, _CODE_NAME, "exec", dont_inherit=True), names)  # noqa: S102 it is what this is for
        if last is not None:
            value = eval(compile(last, _CODE_NAME, "eval", dont_inherit=True), names)  # noqa: S307
        value = _short(value, _VALUE_ITEMS, _VALUE_LENGTH)
    except SystemExit:
        value = None
    except (Exception, KeyboardInterrupt) as error:
        # From the first line of the code on; a SyntaxError has none.
        trace = error.__traceback__
        while trace is not None and trace.tb_frame.f_code.co_filename != _CODE_NAME:
            trace = trace.tb_next
        text = "".join(traceback.format_exception(type(error), error, trace))
        if isinstance(error, KeyboardInterrupt):
            # The server's doing, which counts `timeout_s`.
            text += "usdcc stopped the script: its timeout_s of %d was over, or the client left.\n" % timeout_s
        raise ToolError(text) from None
    finally:
        linecache.cache.pop(_CODE_NAME, None)
        for stream in (sys.stdout, sys.stderr):
            stream.flush()
    if value is None:
        return None
    text = json.dumps(value, ensure_ascii=False)
    return {"value": value if len(text) <= _VALUE_LENGTH else text[:_VALUE_LENGTH] + "... (%d characters)" % len(text)}


def _stepped(stage, steps, can, text, step, what):
    opened = _stage(stage)
    done = []
    while len(done) < max(1, min(steps, 100)) and can(opened):
        done.append(text(opened))
        step(opened)
    if not done:
        raise ToolError("there is nothing to %s in this stage" % what)
    return {"stage": usd.stage_id(opened), "done": done, "undo": usd.undo_text(opened), "redo": usd.redo_text(opened)}


def undo(steps: Annotated[int, "How many steps"] = 1, stage: StageId = None) -> Any:
    """Edit > Undo in a stage. The user's own steps are in the same history, a selection is one
    too, and yours start with "AI: ": see `undo` in get_app_state for what is next, and undo only
    your own unless asked to."""
    return _stepped(stage, steps, usd.can_undo, usd.undo_text, usd.undo, "undo")


def redo(steps: Annotated[int, "How many steps"] = 1, stage: StageId = None) -> Any:
    """Edit > Redo in a stage: brings back what was undone last."""
    return _stepped(stage, steps, usd.can_redo, usd.redo_text, usd.redo, "redo")


def import_asset(
    path: Annotated[str, "The file, with its whole path: glTF, OBJ, PLY, STL, FBX, Alembic or USD"],
    parent: Annotated[str | None, "The prim it goes under; without it, the selected prim, else the default prim"] = None,
    mode: Annotated[
        Literal["convert", "reference", "copy"] | None,
        "convert: a .usdc beside the stage, referenced; reference: the file itself; copy: into the layer being edited",
    ] = None,
    materials: Annotated[Literal["both", "preview", "materialx"] | None, "Which materials to make"] = None,
    payload: Annotated[bool, "A payload in place of a reference"] = False,
    folder: Annotated[str | None, "Where converted files go; without it, imported/<name> beside the layer"] = None,
    existing: Annotated[Literal["keep_both", "replace", "fail"], "When that is there already"] = "keep_both",
    stage: StageId = None,
) -> Any:
    """Brings a model from a file into a stage, like File > Import..., with its materials, and
    its units and up axis corrected. What isn't given is as the user set it in Settings > Import.
    Returns the new prim, the files written and warnings. Undo takes the prim away, not the files."""
    if not os.path.isabs(path) or not os.path.isfile(path):
        raise ToolError("there is no file %s: give its whole path" % path)
    opened = _stage(stage)
    if parent is not None:
        _prim(opened, parent)
    try:
        return usd.import_asset(path, parent, opened, mode=mode, materials=materials, payload=payload, folder=folder, existing=existing)
    except ValueError as error:
        raise ToolError(str(error)) from None


def invoke_action(path: Annotated[str, "The entry's path, as list_actions gives it: \"Mesh/Triangulate\""]) -> Any:
    """Triggers an entry of the main menu, as a click on it does: for what has no Python function.
    It works on the user's selection, in the current stage. What it changes is one undo step. When it
    opens a dialog, the result says so at once: only the user can go on there, so tell them."""
    entries = {entry["path"]: entry for entry in app.menu_actions()}
    entry = entries.get(path)
    if entry is None:
        close = difflib.get_close_matches(path, entries, 5, 0.5)
        raise ToolError("the menu has no %s. %s" % (path, "Close to it: " + ", ".join(close) if close else "list_actions says what it has"))
    if path in _NOT_INVOKED:
        raise ToolError("%s isn't for a client: %s" % (path, _NOT_INVOKED[path]))
    if not entry["enabled"]:
        raise ToolError("%s is greyed out now. Many entries need a selection, or a stage" % path)
    return _MenuAction(path, path.rsplit("/", 1)[-1].rstrip(".\u2026"))


# What a call can't do to the app it runs in, or to the undo step it is.
_NOT_INVOKED = {
    "File/Exit": "it would end the app before it could answer",
    "Edit/Undo": "use the tool undo",
    "Edit/Redo": "use the tool redo",
}

TOOLS = (get_app_state, list_prims, get_prim, get_layers, get_log, screenshot, python_api, validate_stage, list_actions)

# Each with what names its undo step, from the call's arguments: None for a call that is no step.
EDITING_TOOLS = (
    (run_python, lambda arguments: arguments.get("description") or "Run Python"),
    (undo, lambda arguments: None),
    (redo, lambda arguments: None),
    (import_asset, lambda arguments: "Import " + os.path.basename(arguments["path"])),
    (invoke_action, lambda arguments: None),  # the server makes the step, around the entry
)
