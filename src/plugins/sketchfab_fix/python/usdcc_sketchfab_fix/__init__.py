"""SketchFabFix: Tools > Sketchfab > Fix material and Remove outlines.

Fix material: Sketchfab's USD exports author ``material:binding`` relationships without
applying ``MaterialBindingAPI``, so USD (and Hydra) ignore those bindings and
the model renders without its materials. This applies the API schema to every
prim that has a binding but not the schema.

Remove outlines: many toon models draw their outlines as an "inverted hull", a
slightly bigger copy turned inside out, which covers the model wherever back
faces aren't culled. This takes those faces out (docs/done/OUTLINE_HULLS.md),
so that a renderer such as usdcc NPR can draw the lines.
"""

import logging

from pxr import Usd, UsdShade

import usdcc.app
import usdcc.usd

BINDING_PREFIX = "material:binding"

PLUGIN = None


def _has_binding(prim):
    """True if the prim authors a material binding: direct, for a purpose
    (``material:binding:full``) or a collection binding."""
    for rel in prim.GetRelationships():
        name = rel.GetName()
        if (name == BINDING_PREFIX or name.startswith(BINDING_PREFIX + ":")) and rel.GetTargets():
            return True
    return False


def fix_materials(stage):
    """Applies MaterialBindingAPI where it is missing. Returns the fixed paths."""
    fixed = []
    # TraverseAll also reaches inactive, unloaded and abstract prims. Instance
    # proxies are skipped: they can't be edited.
    for prim in stage.TraverseAll():
        if prim.HasAPI(UsdShade.MaterialBindingAPI) or not _has_binding(prim):
            continue
        UsdShade.MaterialBindingAPI.Apply(prim)
        fixed.append(prim.GetPath())
    return fixed


def fix_material():
    stage = usdcc.usd.current_stage()
    if stage is None:
        PLUGIN.log.warning("Fix material: no stage is open")
        return
    fixed = fix_materials(stage)
    if fixed:
        PLUGIN.log.info("Fix material: applied MaterialBindingAPI to %d prim(s)" % len(fixed))
        for path in fixed:
            PLUGIN.log.debug("  %s" % path)
    else:
        PLUGIN.log.info("Fix material: nothing to fix")


def _count(number, noun, plural):
    return "%s %s" % (format(number, ","), noun if number == 1 else plural)


def describe_removal(removal):
    """What ``usdcc.usd.remove_outlines()`` did, as the lines of a message."""
    lines = []
    if removal["deactivated"]:
        lines.append("Deactivated %s" % _count(len(removal["deactivated"]), "mesh", "meshes"))
    if removal["cut"]:
        faces = _count(sum(removal["cut"].values()), "face", "faces")
        lines.append("Cut %s from %s" % (faces, _count(len(removal["cut"]), "mesh", "meshes")))
    if removal["skipped"]:
        lines.append("Left %s alone: the Log panel says why" % _count(len(removal["skipped"]), "mesh", "meshes"))
    if not lines:
        lines.append("No outlines found")
    if removal["instances"]:
        lines.append("%s not searched" % _count(removal["instances"], "instance", "instances"))
    return lines


def remove_outlines():
    stage = usdcc.usd.current_stage()
    if stage is None:
        PLUGIN.log.warning("Remove outlines: no stage is open")
        return
    removal = usdcc.usd.remove_outlines(stage)
    for path in removal["deactivated"]:
        PLUGIN.log.debug("  %s: deactivated" % path)
    for path, faces in removal["cut"].items():
        PLUGIN.log.debug("  %s: %d faces cut" % (path, faces))
    for path, why in removal["skipped"].items():
        PLUGIN.log.warning("Remove outlines: %s was left alone. %s" % (path, why))
    level = logging.WARNING if removal["skipped"] else logging.INFO
    PLUGIN.log.log(
        level,
        "\n".join(describe_removal(removal)),
        extra={"usdcc_toast": True, "usdcc_toast_title": "Remove outlines"},
    )


def activate(plugin):
    global PLUGIN
    PLUGIN = plugin
    usdcc.app.add_menu_action(
        "Tools/Sketchfab/Fix material",
        fix_material,
        tip="Apply MaterialBindingAPI to prims that bind a material without it",
    )
    usdcc.app.add_menu_action(
        "Tools/Sketchfab/Remove outlines",
        remove_outlines,
        tip="Take out the inside-out copies that toon models draw their outlines with",
    )
