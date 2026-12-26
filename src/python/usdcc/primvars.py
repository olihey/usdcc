"""usdcc.primvars: what a prim's primvars are, and whether they're valid (docs/done/PRIMVAR_VIEWER.md).

``info()`` lists them, the inherited ones and the bound material's included, with where each
comes from, how many elements it has and should have, which materials read it, and what's
wrong::

    import usdcc.primvars as primvars

    found = primvars.info("/World/Cup")           # on the current stage; or a Usd.Prim
    for problem in found.all_problems():
        print(problem.severity, problem.message)
    st = found.get("st")                          # None if it has none
    print(st.interpolation, st.element_count, "of", st.expected_count, st.expected_of)

A view of primvars of your own is a ``usdcc.ui.PrimvarView`` registered with
``register_view()``; it's told a ``ViewContext``. A way viewports draw a primvar as lines is
registered with ``register_visualizer()`` (docs/done/PRIMVAR_VISUALIZERS.md §9).

Provisional: these calls may still change, until the UV view has used them.
"""

from __future__ import annotations

import numbers
from array import array
from contextlib import contextmanager
from dataclasses import dataclass, field
from typing import TYPE_CHECKING, Any

from pxr import Gf, Sdf, Usd, UsdGeom, UsdShade

from usdcc import _plugins
from usdcc import usd as _usd

if TYPE_CHECKING:
    from collections.abc import Iterable, Iterator

try:
    import _usdcc_app as _native  # compiled into the app
except ImportError:
    from usdcc import _usd as _native  # a plain Python; usdcc.usd above found its DLLs


@dataclass(frozen=True)
class Problem:
    """Something wrong with one primvar or several."""

    severity: str  # "error", "warning" or "info"
    code: str  # "ElementCount", "IndexRange", ...: doesn't change with the message
    message: str
    primvars: list[str] = field(default_factory=list)


@dataclass(frozen=True)
class Primvar:
    """One primvar of a prim. Its name is without ``primvars:``."""

    name: str
    type: str  # "texCoord2f[]"
    interpolation: str  # "constant" unless authored
    interpolation_authored: bool
    element_size: int
    has_value: bool  # False: only declared, or blocked
    indexed: bool
    unauthored_values_index: int
    time_varying: bool
    value_count: int  # as authored
    element_count: int  # the indices, or the values over the element size
    expected_count: int | None  # what the interpolation needs; None where USD doesn't say
    expected_of: str  # what that's the count of: "points"
    source: str  # "local", "inherited" or "material"
    source_prim: Sdf.Path
    values_layer: str  # the identifiers of the layers with the strongest opinions
    indices_layer: str
    interpolation_layer: str
    id_target: Sdf.Path  # empty but for a string that's the path its relationship targets
    readers: list[Sdf.Path]  # the bound materials that read it
    derived_from: list[str]  # what it's usually worked out from
    problems: list[Problem]


@dataclass(frozen=True)
class Group:
    """Primvars that are one piece of data together, such as joint indices and weights."""

    id: str
    label: str
    members: list[str]
    missing: list[str]  # what should be there besides
    problems: list[Problem]


@dataclass(frozen=True)
class Missing:
    """What a bound material reads and the prim doesn't have."""

    name: str
    uv: bool
    materials: list[Sdf.Path]


@dataclass(frozen=True)
class PrimvarSet:
    """A prim's primvars, by name."""

    prim: Sdf.Path
    primvars: list[Primvar]
    groups: list[Group]
    missing: list[Missing]
    problems: list[Problem]  # about the prim rather than one primvar

    def get(self, name: str) -> Primvar | None:
        """The primvar with that name, or None."""
        return next((primvar for primvar in self.primvars if primvar.name == name), None)

    def all_problems(self) -> list[Problem]:
        """The prim's problems, its primvars' and its groups'."""
        result = list(self.problems)
        for part in [*self.primvars, *self.groups]:
            result += part.problems
        return result


def _prim(prim: Usd.Prim | Sdf.Path | str) -> Usd.Prim:
    if isinstance(prim, Usd.Prim):
        if not prim.IsValid():
            raise ValueError("the prim is gone")
        return prim
    stage = _usd.current_stage()
    if stage is None:
        raise RuntimeError("no stage is open")
    found = stage.GetPrimAtPath(str(prim))
    if not found:
        raise ValueError(f"there's no prim at {prim}")
    return found


def _time_code(time: Usd.TimeCode | float | None) -> Usd.TimeCode:
    return Usd.TimeCode.EarliestTime() if time is None else Usd.TimeCode(time)


def _seconds(time: Usd.TimeCode | float | None) -> float | None:
    code = _time_code(time)
    return None if code.IsDefault() else code.GetValue()


def _problems(dicts: Iterable[dict[str, Any]]) -> list[Problem]:
    return [Problem(**each) for each in dicts]


def _primvar(each: dict[str, Any]) -> Primvar:
    each["source_prim"] = Sdf.Path(each["source_prim"])
    each["id_target"] = Sdf.Path(each["id_target"]) if each["id_target"] else Sdf.Path()
    each["readers"] = [Sdf.Path(path) for path in each["readers"]]
    each["problems"] = _problems(each["problems"])
    return Primvar(**each)


def info(prim: Usd.Prim | Sdf.Path | str, time: Usd.TimeCode | float | None = None, inherited: bool = True, readers: bool = True,
         scan: bool = True) -> PrimvarSet:
    """A prim's primvars with an opinion (a schema's fallback isn't one), at `time`, the
    earliest by default. `prim` is a ``Usd.Prim`` of any stage, or a path on the current one.

    ``inherited=False`` leaves out inherited primvars and the bound material's,
    ``readers=False`` what materials read, and ``scan=False`` the look at every index and
    value: for many prims, or big ones."""
    found = _prim(prim)
    result = _native.primvar_info(found.GetStage(), str(found.GetPath()), _seconds(time), inherited, readers, scan)
    return PrimvarSet(
        prim=Sdf.Path(result["prim"]),
        primvars=[_primvar(each) for each in result["primvars"]],
        groups=[Group(**{**each, "problems": _problems(each["problems"])}) for each in result["groups"]],
        missing=[Missing(each["name"], each["uv"], [Sdf.Path(path) for path in each["materials"]]) for each in result["missing"]],
        problems=_problems(result["problems"]))


def values(prim: Usd.Prim | Sdf.Path | str, name: str, time: Usd.TimeCode | float | None = None, flattened: bool = False) -> Any:
    """A primvar's value as USD has it (a ``Vt`` array, which numpy reads whole), or None
    if there's none: the prim's own, else an inherited one, else the bound material's.
    ``flattened=True`` gives one value for each index. Raises ValueError if its indices
    are outside its values."""
    found = _prim(prim)
    primvar = UsdGeom.PrimvarsAPI(found).FindPrimvarWithInheritance(name)
    if not primvar or not primvar.HasAuthoredValue():
        primvar = None
        if found.IsA(UsdGeom.Gprim):
            for purpose in (UsdShade.Tokens.allPurpose, UsdShade.Tokens.preview, UsdShade.Tokens.full):
                material, _ = UsdShade.MaterialBindingAPI(found).ComputeBoundMaterial(purpose)
                own = UsdGeom.PrimvarsAPI(material.GetPrim()).GetPrimvar(name) if material else None
                if own and own.HasAuthoredValue():
                    primvar = own
                    break
    if primvar is None:
        return None
    code = _time_code(time)
    if not flattened or not primvar.IsIndexed():
        return primvar.Get(code)
    result = primvar.ComputeFlattened(code)
    if result is None:
        raise ValueError(f"the indices of {name} on {found.GetPath()} are outside its values")
    return result


def element_count(prim: Usd.Prim | Sdf.Path | str, interpolation: str, time: Usd.TimeCode | float | None = None) -> int | None:
    """How many elements an interpolation has on a prim: a mesh's points for "vertex". None
    where USD doesn't say, as for a Cube's."""
    found = _prim(prim)
    return _native.primvar_element_count(found.GetStage(), str(found.GetPath()), str(interpolation), _seconds(time))


def focus(stage: Usd.Stage | None = None) -> str:
    """The primvar the Primvars panel and its views look at on `stage` (default: the current
    stage), without ``primvars:``; "" for none. Every panel on the stage shares it."""
    return _usd.stage_manager().primvar_focus(_usd.stage_id(_usd._resolve(stage)))


def set_focus(name: str, stage: Usd.Stage | None = None) -> None:
    """Puts the primvar `name` in focus on `stage` (default: the current stage): the Primvars
    panel picks its row and the views show it. "" for none."""
    _usd.stage_manager().set_primvar_focus(_usd.stage_id(_usd._resolve(stage)), str(name))


@dataclass
class ViewContext:
    """What a primvar view shows (``usdcc.ui.PrimvarView``): the selected prims and the primvar
    in focus. Their primvars are read when asked for, and kept."""

    stage: Usd.Stage | None
    prims: list[Sdf.Path]  # the selected ones, at most 100
    selected: int  # how many are selected
    primvar: str  # in focus, without "primvars:"; "" for none
    time: Usd.TimeCode
    _sets: dict[int, PrimvarSet] = field(default_factory=dict, repr=False, compare=False)

    def primvar_set(self, index: int = 0) -> PrimvarSet | None:
        """The primvars of ``prims[index]``, or None if it's gone."""
        if index not in self._sets:
            prim = self.stage.GetPrimAtPath(self.prims[index]) if self.stage and index < len(self.prims) else None
            if not prim:
                return None
            self._sets[index] = info(prim, self.time)
        return self._sets[index]

    def focused_prim(self) -> Sdf.Path | None:
        """The first selected prim that has the primvar in focus."""
        if not self.primvar:
            return None
        for index, path in enumerate(self.prims):
            found = self.primvar_set(index)
            if found and found.get(self.primvar):
                return path
        return None

    def focused(self) -> Primvar | None:
        """The primvar in focus, on the first selected prim that has it."""
        path = self.focused_prim()
        return self.primvar_set(self.prims.index(path)).get(self.primvar) if path is not None else None

    def focused_values(self, flattened: bool = True) -> Any:
        """Its values, flattened through its indices unless asked not to: those of the values when
        some indices are outside them. None without one."""
        path = self.focused_prim()
        if path is None:
            return None
        prim = self.stage.GetPrimAtPath(path)
        try:
            return values(prim, self.primvar, self.time, flattened)
        except ValueError:
            return values(prim, self.primvar, self.time, False)


def _view_context(cache_id: int, paths: list[str], selected: int, primvar: str, time: float | None) -> ViewContext:
    stage = _usd._stage(cache_id) if cache_id >= 0 else None
    return ViewContext(stage, [Sdf.Path(path) for path in paths], selected, primvar,
                       Usd.TimeCode.Default() if time is None else Usd.TimeCode(time))


# The C++ side of a Python view (ScriptedPrimvarView) calls these.
def _view_context_changed(view: Any, args: tuple, focus_only: bool) -> None:
    view.context = _view_context(*args)
    view.context_changed(view.context, focus_only)


def _view_applies(applies: Any, args: tuple) -> bool:
    return bool(applies(_view_context(*args)))


def register_view(id: str, label: str, cls: type, applies: Any = None) -> None:
    """Adds a view of primvars: a ``usdcc.ui.PrimvarView`` subclass, shown as a tab of the
    Primvars panel and as a panel type of its own, ``primvarView.<id>``. ``applies(context)``,
    given a ``ViewContext``, says when its tab shows; without it, always. Registering an id
    again replaces the view; the built-in ones ("info", "values") can't be. A plugin's goes when
    it reloads. Inside the app only, with PySide6."""
    if not hasattr(_native, "register_primvar_view"):
        raise RuntimeError("primvar views need the running usdcc app")
    _native.register_primvar_view(id, label, cls, applies)
    _plugins.note("Primvar view", label or id)
    _plugins.track(lambda: unregister_view(id))


def unregister_view(id: str) -> bool:
    """Removes a view registered from Python; False if there was none."""
    if not hasattr(_native, "unregister_primvar_view"):
        return False
    return _native.unregister_primvar_view(id)


@dataclass(frozen=True)
class Elements:
    """Elements of one prim, by index: what the Values table's rows are."""

    prim: Sdf.Path
    domain: str  # "points", "faces", "face corners", "curves" or "instances"
    indices: list[int]


def element_selection(stage: Usd.Stage | None = None) -> Elements | None:
    """The elements picked in the Primvars panel on `stage` (default: the current stage), which
    the viewports outline; None for none."""
    prim, domain, indices = _usd.stage_manager().primvar_elements(_usd.stage_id(_usd._resolve(stage)))
    return Elements(Sdf.Path(prim), domain, list(indices)) if prim and indices else None


def set_element_selection(prim: Usd.Prim | Sdf.Path | str | None, domain: str = "", indices: Iterable[int] = (),
                          stage: Usd.Stage | None = None) -> None:
    """Picks elements of `prim` (as ``element_selection()`` has them): the Values table selects
    their rows and the viewports outline them. None, or no indices, picks none. Dropped when the
    prim selection leaves the prim."""
    path = "" if prim is None else str(prim.GetPath() if isinstance(prim, Usd.Prim) else prim)
    _usd.stage_manager().set_primvar_elements(_usd.stage_id(_usd._resolve(stage)), path, str(domain), [int(i) for i in indices])


def register_relation(id: str, label: str, members: Iterable[str], complete: bool = False, same_interpolation: bool = False,
                      same_element_size: bool = False, derived_from: Iterable[str] = ()) -> None:
    """Says that primvars belong together, or what they're derived from. `members` are names
    without ``primvars:``, and a * at the end stands for any text ("groom:*"). With
    `complete`, a prim that has one should have all of them; `same_interpolation` and
    `same_element_size` say that those have to agree. Registering an id again replaces it,
    a built-in one ("skel") too. A plugin's goes when it reloads. For a check of your own,
    write a rule (``usdcc.validation``)."""
    _native.set_primvar_relation(id, label, list(members), complete, same_interpolation, same_element_size, list(derived_from))
    _plugins.note("Primvar relation", label or id)
    _plugins.track(lambda: remove_relation(id))


def remove_relation(id: str) -> bool:
    """Removes a relation; False if there was none."""
    return _native.remove_primvar_relation(id)


def relations() -> list[dict[str, Any]]:
    """Every relation (dicts), the built-in ones included."""
    return _native.primvar_relations()


# --- Editing (docs/done/PRIMVAR_VIEWER.md §19) ----------------------------------------------
#
# Each call edits a whole primvar on the stage's edit target, as one undo step when the stage is
# open in usdcc. It checks everything first: a refusal raises ValueError with the reason and
# writes nothing. It returns the notes: what it overrode in weaker layers, or left behind.


@contextmanager
def _one_step(description: str, stage: Usd.Stage) -> Iterator[None]:
    try:
        _usd.stage_id(stage)
    except (ValueError, RuntimeError, AttributeError):
        yield  # a stage usdcc hasn't open: no undo history to be part of
        return
    with _usd.edit(description, stage):
        yield


def _edit(command: str, description: str, prim: Usd.Prim | Sdf.Path | str, name: str, **args: Any) -> list[str]:
    found = _prim(prim)
    with _one_step(description, found.GetStage()):
        ok, error, notes = _native.primvar_edit(command, found.GetStage(), str(found.GetPath()), str(name), args)
    if not ok:
        raise ValueError(error)
    return list(notes)


def create(prim: Usd.Prim | Sdf.Path | str, name: str, type: str, interpolation: str = "constant", element_size: int = 1) -> list[str]:
    """A new primvar of default values (zeros, empty strings), as many as `interpolation` needs:
    ``create(mesh, "weight", "float[]", "vertex")``."""
    return _edit("create", f"Create {name}", prim, name, type=str(type), interpolation=str(interpolation), element_size=int(element_size))


def author(prim: Usd.Prim | Sdf.Path | str, name: str, values: Any, type: str, interpolation: str = "constant", element_size: int = 1,
           indices: Iterable[int] | None = None) -> list[str]:
    """Writes a whole primvar, replacing what's there: values as USD's Python API takes them for
    `type` (a Vt array, a list of tuples), and indices if it's indexed. Refused if the count isn't
    what `interpolation` needs on the prim, or an index is outside the values. Weaker layers'
    indices are blocked when there are none."""
    return _edit("author", f"Set {name}", prim, name, values=values, type=str(type), interpolation=str(interpolation),
                 element_size=int(element_size), indices=None if indices is None else [int(i) for i in indices])


def remove(prim: Usd.Prim | Sdf.Path | str, name: str) -> list[str]:
    """Takes away the edit target's opinions on `name`. Refused if it has none; ``block()`` hides
    a weaker layer's."""
    return _edit("remove", f"Remove {name}", prim, name)


def block(prim: Usd.Prim | Sdf.Path | str, name: str) -> list[str]:
    """Blocks `name`'s values and indices on the edit target: it's there with no value."""
    return _edit("block", f"Block {name}", prim, name)


def rename(prim: Usd.Prim | Sdf.Path | str, name: str, new_name: str) -> list[str]:
    """`name` as `new_name`; the old one removed on the edit target, or blocked if a weaker layer
    has it. The notes say which materials read the old name."""
    return _edit("rename", f"Rename {name}", prim, name, to=str(new_name))


def duplicate(prim: Usd.Prim | Sdf.Path | str, name: str, new_name: str) -> list[str]:
    """A copy of `name` as `new_name`, its values, indices, interpolation, element size and type."""
    return _edit("duplicate", f"Duplicate {name}", prim, name, to=str(new_name))


def types_like(type: str) -> list[str]:
    """The types with the same data as `type`, which ``set_type()`` takes: "float2[]" for "texCoord2f[]"."""
    return list(_native.primvar_types_like(str(type)))


def set_type(prim: Usd.Prim | Sdf.Path | str, name: str, type: str) -> list[str]:
    """The same values as another type with the same data (``types_like()``)."""
    return _edit("set_type", f"Change {name}'s Type", prim, name, type=str(type))


def set_interpolation(prim: Usd.Prim | Sdf.Path | str, name: str, interpolation: str) -> list[str]:
    """Another interpolation, the values converted: to more elements by indices into the same
    values; to fewer only where each element's values agree (refused with how many don't)."""
    return _edit("set_interpolation", f"Make {name} {interpolation}", prim, name, interpolation=str(interpolation))


def add_indices(prim: Usd.Prim | Sdf.Path | str, name: str) -> list[str]:
    """Equal values merged, with indices to them."""
    return _edit("add_indices", f"Index {name}", prim, name)


def flatten(prim: Usd.Prim | Sdf.Path | str, name: str) -> list[str]:
    """The value each index picks; no indices."""
    return _edit("flatten", f"Flatten {name}", prim, name)


def set_element_size(prim: Usd.Prim | Sdf.Path | str, name: str, element_size: int) -> list[str]:
    """Another element size, where the values still fit (not for an indexed one)."""
    return _edit("set_element_size", f"Set {name}'s Element Size", prim, name, element_size=int(element_size))


def copy(source: Usd.Prim | Sdf.Path | str, target: Usd.Prim | Sdf.Path | str, name: str) -> list[str]:
    """`source`'s `name` written on `target`, which must have as many elements for it (and for
    faces and corners, the same faces). Both on one stage."""
    found = _prim(target)
    return _edit("copy", f"Copy {name}", source, name, to=str(found.GetPath()))


def change_values(prim: Usd.Prim | Sdf.Path | str, name: str, elements: Iterable[int], kind: str = "set",
                  numbers: Iterable[float] = (), component: int = -1, text: str | Iterable[str] | None = None) -> list[str]:
    """Changes elements of a primvar (rows of the Values table: points, faces, face corners; 0 for a
    constant one's whole value), as one undo step. `kind` is "set", "add", "multiply", "clamp" or
    "remap"; `numbers` what it takes (one for every chosen number, or one for each of an element's;
    clamp's low and high; remap's from low, from high, to low, to high); `component` one number of
    each element (0 for x), -1 for all; `text` sets strings and tokens (a list: one for each value of
    an element, as a constant string[]'s). An indexed primvar's shared
    values are copied for the changed rows, so the other rows keep theirs."""
    return _edit("change_values", f"{kind.capitalize()} {name}", prim, name, elements=[int(i) for i in elements], kind=str(kind),
                 numbers=[float(n) for n in numbers], component=int(component),
                 text=None if text is None else text if isinstance(text, str) else [str(each) for each in text])


def add_menu_action(label: str, callback: Any, applies: Any = None, id: str | None = None) -> None:
    """Adds an entry to the Primvars panel's menus: a row's, where ``callback(stage, paths, primvar)``
    gets the selected prims' Sdf.Paths and the row's primvar name, and the panel's own options
    menu, where `primvar` is "". "Group/Action" makes a submenu. It runs as one undo step.
    ``applies`` takes the same arguments and says whether the entry is in the menu. ``id`` says
    what to replace or remove later (by default, the label)."""
    add = getattr(_native, "add_primvar_menu_action", None)
    if add is None:
        raise RuntimeError("the Primvars panel's menus are the app's: this isn't running in usdcc")

    def arguments(cache_id: int, paths: list[str], primvar: str) -> tuple:
        return _usd._stage(cache_id), [Sdf.Path(path) for path in paths], primvar

    add(id or label, label, lambda *plain: callback(*arguments(*plain)),
        None if applies is None else lambda *plain: bool(applies(*arguments(*plain))))
    _plugins.note("Primvar menu action", label)
    _plugins.track(lambda: remove_menu_action(id or label))


def remove_menu_action(id: str) -> bool:
    """Removes an entry added with ``add_menu_action()``, by its id or label."""
    remove_action = getattr(_native, "remove_primvar_menu_action", None)
    return bool(remove_action(id)) if remove_action else False


# --- Visualizers (docs/done/PRIMVAR_VISUALIZERS.md §9) ---------------------------------------
#
# A visualizer draws one primvar of some kinds of prim as lines in the viewport. One from Python
# runs on the main thread, once for each prim each time the lines are rebuilt (a change of the
# stage, the time, the selection or the visualization), never for each frame.


@dataclass(frozen=True)
class VisualizerSubject:
    """What of a prim a visualizer draws: a primvar, a schema attribute (``normals``,
    ``velocities``, ``accelerations``, ``widths``) or a computed one (``faceNormals``)."""

    name: str  # without ``primvars:``
    source: str  # "primvar", "attribute" or "computed"
    type: str  # "normal3f[]"; "" for a computed one
    interpolation: str
    element_size: int
    indexed: bool
    time_varying: bool


@dataclass(frozen=True)
class VisualizerInput:
    """One prim a visualizer draws, and how."""

    prim: Usd.Prim
    subject: VisualizerSubject
    time: Usd.TimeCode
    length: float  # in world units: how long a line is, or what a vector's length is multiplied by
    scale_by_value: bool  # a vector's line is its own length times `length`
    max_lines: int  # at most this many lines for this prim; draw every n-th element past it

    def values(self) -> Any:
        """The subject's values, flattened through their indices; None for a computed subject."""
        if self.subject.source == "primvar":
            return values(self.prim, self.subject.name, self.time, flattened=True)
        if self.subject.source == "attribute":
            return self.prim.GetAttribute(self.subject.name).Get(self.time)
        return None

    def points(self) -> Any:
        """The prim's points (a Vt.Vec3fArray), or None for a prim without them."""
        point_based = UsdGeom.PointBased(self.prim)
        return point_based.GetPointsAttr().Get(self.time) if point_based else None

    def local_to_world(self) -> Any:
        """The prim's local-to-world matrix (a Gf.Matrix4d)."""
        xformable = UsdGeom.Xformable(self.prim)
        return xformable.ComputeLocalToWorldTransform(self.time) if xformable else Gf.Matrix4d(1.0)

    def stride(self, elements: int) -> int:
        """Every how many of `elements` to draw to stay at or under ``max_lines``."""
        budget = max(int(self.max_lines), 1)
        return -(-int(elements) // budget) if elements > budget else 1

    def lines(self, anchors: Any, directions: Any, normals: bool = False, scaled: bool | None = None) -> list[tuple[Any, Any]]:
        """World-space lines from `anchors`, points of the prim, along `directions`, vectors of
        the prim, as long as the options say: ``length``, or the vector's own length times it
        with ``scale_by_value``; `scaled` True or False says which instead. With `normals`,
        directions go by the inverse transpose of the transform, as normals must. Directions of
        no length are left out. Returns (start, end) pairs of Gf.Vec3d, which ``build`` can
        return as they are."""
        if scaled is None:
            scaled = self.scale_by_value
        matrix = self.local_to_world()
        direction_matrix = matrix.GetInverse().GetTranspose() if normals else matrix
        result = []
        for anchor, direction in zip(anchors, directions):
            world = direction_matrix.TransformDir(Gf.Vec3d(*direction))
            size = world.GetLength()
            if not size > 0.0:
                continue
            world = world * self.length if scaled else world * (self.length / size)
            start = matrix.Transform(Gf.Vec3d(*anchor))
            result.append((start, start + world))
        return result


@dataclass
class Lines:
    """What ``build`` may return beyond a plain list of lines: their colours (one (r, g, b, a)
    for all, or one for each line), how many elements it could have drawn and every how many it
    drew, or why it drew nothing."""

    lines: Any = ()  # (start, end) pairs, or a numpy array of shape (n, 2, 3), in world space
    colors: Any = None
    problem: str = ""
    elements: int = 0
    stride: int = 1


def _doubles(values: Any, width: int) -> bytes:
    # Native doubles, `width` to an item, from a numpy array or nested sequences.
    if values is None:
        return b""
    if hasattr(values, "astype") and hasattr(values, "tobytes"):
        return values.astype("float64").reshape(-1).tobytes()
    flat: list[float] = []

    def add(item: Any) -> None:
        if isinstance(item, numbers.Real):
            flat.append(float(item))
        else:
            for each in item:
                add(each)

    add(values)
    if len(flat) % width:
        raise ValueError(f"{len(flat)} numbers aren't a whole number of {width}s")
    return array("d", flat).tobytes()


def _subject(args: tuple) -> VisualizerSubject:
    return VisualizerSubject(*args)


# The C++ side of a Python visualizer (scripted_primvar_visualizer.cpp) calls these.
def _visualizer_build(build: Any, cache_id: int, path: str, time: float | None, subject: tuple, length: float,
                      scale_by_value: bool, max_lines: int) -> tuple:
    stage = _usd._stage(cache_id)
    prim = stage.GetPrimAtPath(path) if stage else Usd.Prim()
    if not prim:
        return b"", b"", "The prim isn't on the stage.", 0, 1
    given = VisualizerInput(prim, _subject(subject), Usd.TimeCode.Default() if time is None else Usd.TimeCode(time), float(length),
                            bool(scale_by_value), int(max_lines))
    answer = build(given)
    if answer is None:
        return b"", b"", "", 0, 1
    if isinstance(answer, str):
        return b"", b"", answer, 0, 1
    if not isinstance(answer, Lines):
        answer = Lines(answer)
    colors = answer.colors
    if colors is not None and len(colors) and isinstance(colors[0], numbers.Real):
        colors = [colors]
    if colors is not None:
        colors = [tuple(color) + (1.0,) * (4 - len(color)) for color in colors]
    return _doubles(answer.lines, 6), _doubles(colors, 4), str(answer.problem), int(answer.elements), int(answer.stride)


def _visualizer_applies(applies: Any, cache_id: int, path: str, subject: tuple) -> bool:
    stage = _usd._stage(cache_id)
    prim = stage.GetPrimAtPath(path) if stage else Usd.Prim()
    return bool(prim) and bool(applies(prim, _subject(subject)))


def register_visualizer(id: str, label: str, build: Any, prim_types: Iterable[str] = (), names: Iterable[str] = (),
                        roles: Iterable[str] = (), types: Iterable[str] = (), interpolations: Iterable[str] = (),
                        sources: Iterable[str] = (), applies: Any = None, color: tuple[float, ...] = (1.0, 1.0, 1.0)) -> None:
    """Adds a way viewports draw a primvar or schema attribute as lines, in their Visualize menu
    and the Primvars panel's Show in Viewports. ``build(input)`` gets a ``VisualizerInput`` and
    returns the prim's lines in world space: a list of (start, end) pairs, a numpy array of shape
    (n, 2, 3), a ``Lines``, a str saying why it drew nothing, or None. It runs on the main
    thread, once for each prim each time the lines are rebuilt.

    What it can draw is said as data, as in C++ (docs/done/PRIMVAR_VISUALIZERS.md §3): `prim_types`
    are schema names ("Mesh", "BasisCurves", "PointBased"), each with those derived from it;
    `names` (without ``primvars:``) or `roles` ("Normal", "Vector", "Point", "Color"), one of
    either; `types` ("float3" stands for "float3[]" and "normal3f" too); `interpolations`;
    `sources` ("primvar", "attribute", "computed"). Empty means any, but a computed subject only
    where asked for. ``applies(prim, subject)`` can turn a prim down. `color` is the HUD's, and
    the lines' unless ``build`` gives its own. Registering an id again replaces it. A plugin's
    goes when it reloads. Inside the app only."""
    register = getattr(_native, "register_primvar_visualizer", None)
    if register is None:
        raise RuntimeError("primvar visualizers need the running usdcc app")
    rgba = tuple(float(c) for c in color) + (1.0,) * (4 - len(tuple(color)))
    register(id, label, build, [str(t) for t in prim_types], [str(n) for n in names], [str(r) for r in roles], [str(t) for t in types],
             [str(i) for i in interpolations], [str(s) for s in sources], applies, rgba[:4])
    _plugins.note("Primvar visualizer", label or id)
    _plugins.track(lambda: unregister_visualizer(id))


def unregister_visualizer(id: str) -> bool:
    """Removes a visualizer registered from Python; False if there was none."""
    unregister = getattr(_native, "unregister_primvar_visualizer", None)
    return bool(unregister(id)) if unregister else False


def visualizers() -> dict[str, str]:
    """Every visualizer, as {id: label}: the built-in ones ("usdcc.normals", "usdcc.faceNormals",
    "usdcc.vectors", "usdcc.restOffsets", "usdcc.tangentFrames", "usdcc.widths") and plugins'.
    Inside the app only; empty outside it."""
    listed = getattr(_native, "primvar_visualizers", None)
    return dict(listed()) if listed else {}
