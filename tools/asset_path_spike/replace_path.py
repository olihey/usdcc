"""Spike for docs/ASSET_PATH_ACTIONS.md phase 1: `ctx.replace_path()`.

Where an asset path is written (a "site"), and rewriting it there and nowhere else.
Three kinds of site, the ones the plan names (§4.2, §5.2):

  - an asset attribute's value: its default, one time sample, or one element of an
    asset[] value in either;
  - a reference or payload: one entry of one part of a prim spec's list op;
  - a sublayer: one entry of a layer's subLayers.

Pure Sdf/Usd, no Qt, so it runs with `pip install usd-core`. The C++ would sit beside
prim_actions::changeArc() and layer_actions::setSublayerOffset(), each write wrapped
in UndoManager::apply(stage, site.layer, ...) so it is one undo step on the layer it
changes, and Peers sees it as the ops of that layer.

Not product code: names and shapes are for discussion.
"""

from __future__ import annotations

from dataclasses import dataclass, field, replace
from typing import Optional

from pxr import Sdf, Usd

ATTRIBUTE = "attribute"
REFERENCE = "reference"
PAYLOAD = "payload"
SUBLAYER = "sublayer"

PARTS = ("explicit", "prepended", "appended", "added", "deleted", "ordered")
_PART_ATTR = {
    "explicit": "explicitItems",
    "prepended": "prependedItems",
    "appended": "appendedItems",
    "added": "addedItems",
    "deleted": "deletedItems",
    "ordered": "orderedItems",
}


@dataclass(frozen=True)
class Site:
    """Where one asset path is written. Addresses by position, and keeps the text it
    saw, so a stale site (the layer changed since the menu was built) is refused
    rather than writing over the wrong entry."""

    kind: str
    layer: str  # identifier
    spec: Sdf.Path  # attribute spec, prim spec, or the pseudo-root for a sublayer
    asset_path: str  # as written, when the site was found
    time: Optional[float] = None  # attribute: None = default
    element: Optional[int] = None  # attribute: index in an asset[] value
    part: Optional[str] = None  # reference/payload: list op part
    index: Optional[int] = None  # reference/payload: index in that part; sublayer: index
    # Where the layer sits relative to the stage that showed it (see site_scope()).
    scope: str = "local"
    notes: tuple = field(default_factory=tuple)


class Refused(Exception):
    """replace_path() wrote nothing. The message is what a toast would say."""


# --------------------------------------------------------------------------- finding


def _local_layers(stage: Usd.Stage):
    return {l.identifier for l in stage.GetLayerStack(includeSessionLayers=True)}


def site_scope(stage: Usd.Stage, layer: Sdf.Layer) -> str:
    """'local': in the stage's own layer stack (root, sublayers, session).
    'arc': inside something a reference or payload brought in, i.e. someone else's
    file, often a library asset on a server."""
    return "local" if layer.identifier in _local_layers(stage) else "arc"


def _asset_values(value):
    """(element, text) for an SdfAssetPath or an asset[] value."""
    if isinstance(value, Sdf.AssetPath):
        return [(None, value.path)]
    try:
        return [(i, v.path) for i, v in enumerate(value) if isinstance(v, Sdf.AssetPath)]
    except TypeError:
        return []


def attribute_sites(stage: Usd.Stage, attr: Usd.Attribute):
    """Every place `attr`'s asset value is written, strongest first: each spec of its
    property stack, its default and each sample, each element of an array."""
    sites = []
    for spec in attr.GetPropertyStack(Usd.TimeCode.Default()):
        layer = spec.layer
        scope = site_scope(stage, layer)
        if spec.HasDefaultValue():
            for element, text in _asset_values(spec.default):
                sites.append(Site(ATTRIBUTE, layer.identifier, spec.path, text, None, element, scope=scope))
        for t in layer.ListTimeSamplesForPath(spec.path):
            for element, text in _asset_values(layer.QueryTimeSample(spec.path, t)):
                sites.append(Site(ATTRIBUTE, layer.identifier, spec.path, text, t, element, scope=scope))
    return sites


def _list_proxy(prim_spec: Sdf.PrimSpec, kind: str):
    return prim_spec.referenceList if kind == REFERENCE else prim_spec.payloadList


def arc_sites(stage: Usd.Stage, prim: Usd.Prim):
    """Every reference and payload entry with an asset path in `prim`'s prim stack.
    Includes deletes: they hold a path too, and a pin change that leaves the delete
    on the old path is a quiet behaviour change."""
    sites = []
    for spec in prim.GetPrimStack():
        layer = spec.layer
        scope = site_scope(stage, layer)
        for kind in (REFERENCE, PAYLOAD):
            proxy = _list_proxy(spec, kind)
            for part in PARTS:
                for i, item in enumerate(getattr(proxy, _PART_ATTR[part])):
                    if item.assetPath:  # internal arcs have none
                        sites.append(Site(kind, layer.identifier, spec.path, item.assetPath,
                                          part=part, index=i, scope=scope))
    return sites


def sublayer_sites(stage: Usd.Stage):
    sites = []
    for layer in stage.GetLayerStack(includeSessionLayers=True):
        for i, path in enumerate(layer.subLayerPaths):
            sites.append(Site(SUBLAYER, layer.identifier, Sdf.Path.absoluteRootPath, path, index=i,
                              scope="local"))
    return sites


# --------------------------------------------------------------------------- writing


def why_not(site: Site, stage: Optional[Usd.Stage] = None) -> Optional[str]:
    """A reason replace_path() would refuse, without touching anything: what a menu's
    `disabled` would show."""
    layer = Sdf.Layer.Find(site.layer)
    if not layer:
        return "The layer it is written in is no longer open"
    if not layer.permissionToEdit:
        return f"{layer.GetDisplayName()} can't be edited"
    if site.scope == "arc":
        return f"Written inside {layer.GetDisplayName()}, which this stage references"
    if stage is not None and site.kind == SUBLAYER:
        target = stage.GetEditTarget().GetLayer()
        resolved = _sublayer_identifier(layer, site.asset_path)
        if target and resolved and target.identifier == resolved:
            return "It is the edit target; pick another layer to edit first"
        old = Sdf.Layer.FindRelativeToLayer(layer, site.asset_path)
        if old and old.dirty:
            # Nothing would hold it once its path is gone: USD drops it, edits and all.
            return f"{old.GetDisplayName()} has unsaved changes; save or revert it first"
    return None


def _sublayer_identifier(parent: Sdf.Layer, path: str) -> Optional[str]:
    found = Sdf.Layer.FindRelativeToLayer(parent, path)
    return found.identifier if found else None


def replace_path(site: Site, new_path: str, stage: Optional[Usd.Stage] = None) -> Site:
    """Write `new_path` where `site` says, and nowhere else. Returns the site as it is
    now (to undo with, or to chain). Raises Refused with nothing written."""
    reason = why_not(site, stage)
    if reason:
        raise Refused(reason)
    layer = Sdf.Layer.Find(site.layer)
    writer = {ATTRIBUTE: _replace_attribute, REFERENCE: _replace_arc, PAYLOAD: _replace_arc,
              SUBLAYER: _replace_sublayer}[site.kind]
    with Sdf.ChangeBlock():
        writer(layer, site, new_path)
    return replace(site, asset_path=new_path)


def _stale(site: Site, found: str):
    raise Refused(f"It changed since the menu opened: {site.asset_path!r} is now {found!r}")


def _with_element(value, site: Site, new_path: str):
    if site.element is None:
        if not isinstance(value, Sdf.AssetPath):
            raise Refused("The value is no longer a single asset path")
        if value.path != site.asset_path:
            _stale(site, value.path)
        return Sdf.AssetPath(new_path)
    items = list(value)
    if site.element >= len(items):
        raise Refused("The array is shorter than when the menu opened")
    if items[site.element].path != site.asset_path:
        _stale(site, items[site.element].path)
    items[site.element] = Sdf.AssetPath(new_path)
    return Sdf.AssetPathArray(items)


def _replace_attribute(layer: Sdf.Layer, site: Site, new_path: str):
    spec = layer.GetAttributeAtPath(site.spec)
    if not spec:
        raise Refused("The attribute is no longer written in that layer")
    if site.time is None:
        if not spec.HasDefaultValue():
            raise Refused("The attribute no longer has a value there")
        spec.default = _with_element(spec.default, site, new_path)
    else:
        if site.time not in layer.ListTimeSamplesForPath(site.spec):
            raise Refused(f"There is no longer a sample at {site.time:g}")
        value = layer.QueryTimeSample(site.spec, site.time)
        layer.SetTimeSample(site.spec, site.time, _with_element(value, site, new_path))


def _replace_arc(layer: Sdf.Layer, site: Site, new_path: str):
    spec = layer.GetPrimAtPath(site.spec)
    if not spec:
        raise Refused("The prim is no longer written in that layer")
    proxy = _list_proxy(spec, site.kind)
    items = list(getattr(proxy, _PART_ATTR[site.part]))
    if site.index >= len(items):
        raise Refused("The list is shorter than when the menu opened")
    old = items[site.index]
    if old.assetPath != site.asset_path:
        _stale(site, old.assetPath)
    cls = Sdf.Reference if site.kind == REFERENCE else Sdf.Payload
    if cls is Sdf.Reference:
        new = Sdf.Reference(new_path, old.primPath, old.layerOffset, old.customData)
    else:
        new = Sdf.Payload(new_path, old.primPath, old.layerOffset)
    items[site.index] = new
    # Set this one part only. ReplaceItemEdits() (what changeArc() uses) would also
    # rewrite an equal entry in every other part, deletes included.
    setattr(proxy, _PART_ATTR[site.part], items)


def _replace_sublayer(layer: Sdf.Layer, site: Site, new_path: str):
    paths = list(layer.subLayerPaths)
    if site.index >= len(paths):
        raise Refused("The layer has fewer sublayers than when the menu opened")
    if paths[site.index] != site.asset_path:
        _stale(site, paths[site.index])
    if new_path in paths and paths.index(new_path) != site.index:
        raise Refused(f"{new_path} is already a sublayer of {layer.GetDisplayName()}")
    offset = layer.subLayerOffsets[site.index]
    # Write the one entry; the offset stays at the same index. (Setting the whole
    # list would drop every offset.)
    layer.subLayerPaths[site.index] = new_path
    if layer.subLayerOffsets[site.index] != offset:
        layer.subLayerOffsets[site.index] = offset


# --------------------------------------------------------------------------- while sharing


def override_path(site: Site, new_path: str, live: Sdf.Layer) -> None:
    """While a stage is shared only the live layer is synced (docs/SHARED_STAGE.md §2), so
    a write into the site's own layer would reach no peer. Instead: an opinion in `live`
    that has the same effect where USD allows one.

    - attribute: the whole value at that time, with the one path changed;
    - reference/payload: delete the old entry and prepend the new one. Works because
      the live layer is in the same layer stack, but the new arc moves to the front
      (strongest) of the list;
    - sublayer: no override exists. Refused.
    """
    if site.scope == "arc" and site.kind != ATTRIBUTE:
        raise Refused("Written inside a referenced file")
    if site.kind == SUBLAYER:
        raise Refused("A sublayer can't be changed while the stage is shared")
    layer = Sdf.Layer.Find(site.layer)
    new_path = reanchor(new_path, layer, live)
    with Sdf.ChangeBlock():
        if site.kind == ATTRIBUTE:
            src = layer.GetAttributeAtPath(site.spec)
            # Variant paths map to the plain prim path in a stronger layer only if the
            # variant is selected; good enough for a spike.
            path = site.spec.StripAllVariantSelections()
            prim = Sdf.CreatePrimInLayer(live, path.GetPrimPath())
            dst = live.GetAttributeAtPath(path) or Sdf.AttributeSpec(prim, path.name, src.typeName)
            if site.time is None:
                dst.default = _with_element(src.default, site, new_path)
            else:
                value = layer.QueryTimeSample(site.spec, site.time)
                # A time sample in a stronger layer hides every sample below, so copy them all.
                for t in layer.ListTimeSamplesForPath(site.spec):
                    live.SetTimeSample(path, t, layer.QueryTimeSample(site.spec, t))
                live.SetTimeSample(path, site.time, _with_element(value, site, new_path))
        else:
            src = _list_proxy(layer.GetPrimAtPath(site.spec), site.kind)
            old = list(getattr(src, _PART_ATTR[site.part]))[site.index]
            if old.assetPath != site.asset_path:
                _stale(site, old.assetPath)
            spec = Sdf.CreatePrimInLayer(live, site.spec.StripAllVariantSelections())
            dst = _list_proxy(spec, site.kind)
            cls = Sdf.Reference if site.kind == REFERENCE else Sdf.Payload
            new = (Sdf.Reference(new_path, old.primPath, old.layerOffset, old.customData)
                   if cls is Sdf.Reference else Sdf.Payload(new_path, old.primPath, old.layerOffset))
            dst.deletedItems = list(dst.deletedItems) + [old]
            dst.prependedItems = [new] + list(dst.prependedItems)


def reanchor(path: str, written_in: Sdf.Layer, to: Sdf.Layer) -> str:
    """`path` as `written_in` meant it, written so that `to` means the same. Only for
    file paths: a relative path under a URI scheme is the resolver's business, and
    usdcc would need it (Resolver::CreateIdentifier and back) to do this right."""
    import os

    if not path.startswith(("./", "../")) or written_in.identifier == to.identifier:
        return path
    absolute = written_in.ComputeAbsolutePath(path)
    if to.anonymous or not to.realPath:
        return absolute  # what SHARED_STAGE.md §10 #3 found: an absolute path
    rel = os.path.relpath(absolute, os.path.dirname(to.realPath)).replace(os.sep, "/")
    return rel if rel.startswith("../") else "./" + rel
