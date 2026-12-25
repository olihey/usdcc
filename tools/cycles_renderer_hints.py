"""Cycles' render settings laid out as Blender's Render properties are, as a renderer
hints file (docs/done/RENDERER_HINTS.md section 5).

hdCycles lists three settings of its own and every input of Cycles' integrator, as
cycles:integrator:<socket>, with no groups. Blender has the same settings in panels.
generate() reads three files of Blender's source to put each setting in its panel:

- intern/cycles/scene/integrator.cpp: the integrator's sockets, which are the keys;
- intern/cycles/blender/sync.cpp: which of Blender's properties each socket is set from;
- intern/cycles/blender/addon/ui.py and properties.py: the panel that shows the property,
  and the property's description and range.

A setting Blender has no property for is placed by BY_HAND. A range is only taken where
Blender hands the property's value to Cycles as it is.

Standard library only. As a program:

    python tools/cycles_renderer_hints.py <blender source>            # writes the two files
    python tools/cycles_renderer_hints.py --check <cycles source>     # what no group names

The first writes deps/usd-plugins/hints/HdCyclesPlugin.json, which the Cycles pack ships,
and test_data/cycles/renderer_setting_keys.json, the keys it was made for. The second
compares the hints with another Cycles source (the pack's build does, with the one it
builds), and exits with 1 when they differ.
"""

from __future__ import annotations

import argparse
import ast
import fnmatch
import json
import re
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
HINTS = REPO / "deps" / "usd-plugins" / "hints" / "HdCyclesPlugin.json"
KEYS = REPO / "test_data" / "cycles" / "renderer_setting_keys.json"

RENDERER = "HdCyclesPlugin"
PREFIX = "cycles:integrator:"
OTHER = "Other"

# The settings hdCycles lists besides the integrator's (src/hydra/render_delegate.cpp),
# with their group.
SESSION = [
    ("cycles:samples", "Sampling"),
    ("cycles:time_limit", "Sampling"),
    ("cycles:sample_offset", "Sampling:Advanced:Sample Subset"),
]

# Panels Blender has once for the viewport and once for final renders, where Cycles has
# one setting: both become the panel they are in. A longer name is replaced first.
MERGED = {
    "Sampling:Viewport": "Sampling",
    "Sampling:Render": "Sampling",
    "Fast GI Approximation": "Light Paths:Fast GI Approximation",
}

# Sockets Blender sets from something other than a property of the scene's Cycles
# settings, or not at all: where they go, in the order they are shown.
BY_HAND = {
    "aa_samples": "Sampling:Advanced",
    "use_custom_pixel_jitter_sample": "Sampling:Advanced",
    "sample_subset_offset": "Sampling:Advanced:Sample Subset",
    "use_denoise": "Sampling:Denoise",
    "denoiser_type": "Sampling:Denoise",
    "denoise_start_sample": "Sampling:Denoise",
    "denoiser_passes": "Sampling:Denoise",
    "denoiser_prefilter": "Sampling:Denoise",
    "denoiser_quality": "Sampling:Denoise",
    "denoise_use_gpu": "Sampling:Denoise",
    "denoiser_upscale_factor": "Sampling:Denoise",
    "ao_factor": "Light Paths:Fast GI Approximation",
    "ao_distance": "Light Paths:Fast GI Approximation",
    "ao_additive_factor": "Light Paths:Fast GI Approximation",
    "motion_blur": "Motion Blur",
    "use_direct_light": "Contributions",
    "use_indirect_light": "Contributions",
    "use_diffuse": "Contributions",
    "use_glossy": "Contributions",
    "use_transmission": "Contributions",
    "use_emission": "Contributions",
}

# Groups of BY_HAND that no panel of Blender's is named as, and whether they start open.
HAND_GROUPS = {"Contributions": False}


def sockets(integrator_cpp):
    """The integrator's sockets that are a bool, a number, a choice or a text, as (name, UI name),
    in the order Cycles defines them. usdcc shows no other: not an array, a color or a vector."""
    start = integrator_cpp.find("NODE_DEFINE(Integrator)")
    end = integrator_cpp.find("return type;", start)
    if start < 0 or end < 0:
        raise ValueError("No NODE_DEFINE(Integrator) in the integrator's source")
    found = re.findall(r'SOCKET_(?:BOOLEAN|INT|UINT|FLOAT|ENUM|STRING)\(\s*(\w+)\s*,\s*"([^"]+)"', integrator_cpp[start:end])
    if len(found) < 20:
        raise ValueError(f"Only {len(found)} sockets in NODE_DEFINE(Integrator)")
    return found


def keys(integrator_cpp):
    """The keys hdCycles lists: its own three, then the integrator's."""
    return [key for key, _ in SESSION] + [PREFIX + name for name, _ in sockets(integrator_cpp)]


def _properties_set(sync_cpp):
    """{socket: [(property, direct)]}: the properties of the scene's Cycles settings that
    sync.cpp reads where it sets the socket. `direct` when the value goes in as it is."""
    result = {}
    for match in re.finditer(r"integrator->set_(\w+)\((.*?)\);", sync_cpp, re.S):
        socket, argument = match.group(1), match.group(2).strip()
        direct = re.fullmatch(r'get_(?:int|float|boolean)\(\s*cscene\s*,\s*"(\w+)"\s*\)', argument)
        for name in re.findall(r'get_\w+\(\s*cscene\s*,\s*"(\w+)"', argument):
            entry = (name, bool(direct))
            if entry not in result.setdefault(socket, []):
                result[socket].append(entry)
    return result


def _constant(node):
    """The value of a literal, a negative number included. None for anything else."""
    if isinstance(node, ast.Constant):
        return node.value
    if isinstance(node, ast.UnaryOp) and isinstance(node.op, ast.USub) and isinstance(node.operand, ast.Constant):
        return -node.operand.value
    return None


def _properties(properties_py):
    """{property: {"help", "min", "max"}} of CyclesRenderSettings, those it states."""
    result = {}
    for node in ast.parse(properties_py).body:
        if not (isinstance(node, ast.ClassDef) and node.name == "CyclesRenderSettings"):
            continue
        for entry in node.body:
            if not (isinstance(entry, ast.AnnAssign) and isinstance(entry.target, ast.Name)
                    and isinstance(entry.annotation, ast.Call)):
                continue
            stated = {}
            for keyword in entry.annotation.keywords:
                value = _constant(keyword.value)
                if keyword.arg == "description" and isinstance(value, str) and value:
                    stated["help"] = value
                elif keyword.arg in ("min", "max") and isinstance(value, (int, float)) and not isinstance(value, bool):
                    stated[keyword.arg] = value
            result[entry.target.id] = stated
    if not result:
        raise ValueError("No CyclesRenderSettings in properties.py")
    return result


def _panels(ui_py):
    """The Render tab's panels, in the file's order: (group, starts open, properties of
    the scene's Cycles settings it shows, in order, its header's first)."""
    classes = {}
    order = []
    for node in ast.parse(ui_py).body:
        if not (isinstance(node, ast.ClassDef) and node.name.startswith("CYCLES_RENDER_PT_")):
            continue
        stated = {"label": "", "parent": None, "closed": False, "shown": []}
        methods = {}
        for entry in node.body:
            if isinstance(entry, ast.Assign) and len(entry.targets) == 1 and isinstance(entry.targets[0], ast.Name):
                name = entry.targets[0].id
                if name == "bl_label":
                    stated["label"] = _constant(entry.value) or ""
                elif name == "bl_parent_id":
                    stated["parent"] = _constant(entry.value)
                elif name == "bl_options":
                    stated["closed"] = "DEFAULT_CLOSED" in ast.dump(entry.value)
                elif name == "bl_context" and _constant(entry.value) != "render":
                    stated = None
                    break
            elif isinstance(entry, ast.FunctionDef):
                methods[entry.name] = entry
        if stated is None or not stated["label"]:
            continue
        for method in ("draw_header", "draw"):
            for call in ast.walk(methods[method]) if method in methods else ():
                if (isinstance(call, ast.Call) and isinstance(call.func, ast.Attribute) and call.func.attr == "prop"
                        and len(call.args) >= 2 and isinstance(call.args[0], ast.Name) and call.args[0].id == "cscene"
                        and isinstance(_constant(call.args[1]), str)):
                    stated["shown"].append((call.lineno, call.col_offset, _constant(call.args[1])))
        # ast.walk() isn't in source order.
        stated["shown"] = list(dict.fromkeys(name for _, _, name in sorted(stated["shown"])))
        classes[node.name] = stated
        order.append(node.name)

    def group(name):
        parts = []
        while name in classes:
            parts.append(classes[name]["label"])
            name = classes[name]["parent"]
        return _merged(":".join(reversed(parts)))

    return [(group(name), not classes[name]["closed"], classes[name]["shown"]) for name in order]


def _merged(group):
    for old in sorted(MERGED, key=len, reverse=True):
        if group == old or group.startswith(old + ":"):
            return MERGED[old] + group[len(old):]
    return group


def generate(integrator_cpp, sync_cpp, ui_py, properties_py, source=""):
    """The hints, as the JSON's object, and a report: {"by_hand": the sockets BY_HAND
    placed, "ungrouped": those nothing placed}."""
    panels = _panels(ui_py)
    set_from = _properties_set(sync_cpp)
    stated = _properties(properties_py)
    # The first panel that shows a property, and the property's place in it.
    shown_in = {}
    for group, _, shown in panels:
        for index, name in enumerate(shown):
            shown_in.setdefault(name, (group, index))

    # Per group: (place in the panel, key). Blender's order first, then BY_HAND's.
    members = {}
    settings = {}
    report = {"by_hand": [], "ungrouped": []}
    for key, group in SESSION:
        members.setdefault(group, []).append((-1, key))
    hand_order = {name: index for index, name in enumerate(BY_HAND)}
    for name, _ in sockets(integrator_cpp):
        key = PREFIX + name
        # A final render's property before the viewport's, then one of the socket's name.
        candidates = sorted(set_from.get(name, []), key=lambda entry: entry[0].startswith("preview_"))
        candidates += [(name, False)]
        placed = next(((prop, direct) for prop, direct in candidates if prop in shown_in), None)
        if placed:
            prop, direct = placed
            group, index = shown_in[prop]
            members.setdefault(group, []).append((index, key))
            hint = {}
            if "help" in stated.get(prop, {}):
                hint["help"] = stated[prop]["help"]
            if direct:
                hint.update({bound: stated[prop][bound] for bound in ("min", "max") if bound in stated.get(prop, {})})
            if hint:
                settings[key] = hint
        elif name in BY_HAND:
            members.setdefault(BY_HAND[name], []).append((1000 + hand_order[name], key))
            report["by_hand"].append(name)
        else:
            report["ungrouped"].append(name)

    groups = []
    opens = {group: is_open for group, is_open, _ in panels}
    opens.update({group: is_open for group, is_open in HAND_GROUPS.items() if group not in opens})
    order = list(dict.fromkeys(group for group, _, _ in panels))
    for group in members:
        if group in order:
            continue
        # A group that isn't a panel of Blender's: after the groups it is beside.
        parent = group.rpartition(":")[0]
        beside = [index for index, other in enumerate(order) if parent and (other == parent or other.startswith(parent + ":"))]
        order.insert(beside[-1] + 1 if beside else len(order), group)
    for group in order:
        if group not in members:
            continue
        entry = {"name": group, "keys": [key for _, key in sorted(members[group], key=lambda member: member[0])]}
        # usdcc opens a group inside no other whatever its hints say: only a panel inside
        # another keeps Blender's closed start.
        if ":" in group and not opens.get(group, True):
            entry["expanded"] = False
        groups.append(entry)
    # A group inside another that only holds others is listed too, for whether it starts open.
    for group in [entry["name"] for entry in groups]:
        parts = group.split(":")
        for depth in range(2, len(parts)):
            parent = ":".join(parts[:depth])
            if all(entry["name"] != parent for entry in groups):
                index = next(i for i, entry in enumerate(groups) if entry["name"].startswith(parent + ":"))
                groups.insert(index, {"name": parent, "keys": [], **({} if opens.get(parent, True) else {"expanded": False})})
    hints = {"renderer": RENDERER}
    if source:
        hints["source"] = source
    hints["groups"] = groups
    hints["settings"] = dict(sorted(settings.items()))
    return hints, report


def drift(hints, listed):
    """What `hints` and the keys `listed` don't agree on: {"ungrouped": keys no group
    names, "unused": the keys of the hints that name none}. As rendererHintsDrift() of
    renderer_hints.h has it."""
    def names(pattern):
        return any(fnmatch.fnmatchcase(key, pattern) for key in listed)

    patterns = [(group["name"], pattern) for group in hints.get("groups", []) for pattern in group.get("keys", [])]
    ungrouped = [key for key in listed if not any(fnmatch.fnmatchcase(key, pattern) for _, pattern in patterns)]
    unused = [f"{group}: {pattern}" for group, pattern in patterns if not names(pattern)]
    unused += [f"settings: {key}" for key in hints.get("settings", {}) if key not in listed]
    return {"ungrouped": ungrouped, "unused": unused}


def _read(root, *candidates):
    for candidate in candidates:
        if (root / candidate).is_file():
            return (root / candidate).read_text(encoding="utf-8")
    raise ValueError(f"{root} has none of: {', '.join(candidates)}")


def integrator_source(root):
    """integrator.cpp of a Blender source tree, or of Cycles' own repository."""
    return _read(Path(root), "intern/cycles/scene/integrator.cpp", "src/scene/integrator.cpp")


def _version(root):
    text = _read(Path(root), "source/blender/blenkernel/BKE_blender_version.h")
    number = re.search(r"#define BLENDER_VERSION (\d+)", text)
    patch = re.search(r"#define BLENDER_VERSION_PATCH (\d+)", text)
    if not number:
        return ""
    return f"{int(number.group(1)) // 100}.{int(number.group(1)) % 100}" + (f".{patch.group(1)}" if patch else "")


def _write(file, content):
    file.parent.mkdir(parents=True, exist_ok=True)
    with open(file, "w", encoding="utf-8", newline="\n") as output:
        output.write(json.dumps(content, indent=2) + "\n")


def main(arguments):
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("blender", nargs="?", help="a Blender source tree to write the hints from")
    parser.add_argument("--check", metavar="SOURCE", help="a Cycles or Blender source tree to compare the hints with")
    options = parser.parse_args(arguments)
    try:
        if options.check:
            result = drift(json.loads(HINTS.read_text(encoding="utf-8")), keys(integrator_source(options.check)))
            for title, found in (("In no group (shown under Other)", result["ungrouped"]),
                                 ("In the hints, and not a setting", result["unused"])):
                if found:
                    print(f"{title}: {', '.join(found)}")
            if not (result["ungrouped"] or result["unused"]):
                print(f"{HINTS.name} names every setting of {options.check}")
            return 1 if result["ungrouped"] or result["unused"] else 0
        if not options.blender:
            parser.error("name a Blender source tree, or --check a Cycles one")
        root = Path(options.blender)
        integrator = integrator_source(root)
        version = _version(root)
        hints, report = generate(
            integrator,
            _read(root, "intern/cycles/blender/sync.cpp"),
            _read(root, "intern/cycles/blender/addon/ui.py"),
            _read(root, "intern/cycles/blender/addon/properties.py"),
            source=f"tools/cycles_renderer_hints.py, from Blender {version}'s Render properties" if version else "",
        )
    except (OSError, ValueError, SyntaxError) as error:
        print(error, file=sys.stderr)
        return 1
    _write(HINTS, hints)
    _write(KEYS, {"source": f"Blender {version}" if version else "", "keys": keys(integrator)})
    placed = sum(len(group["keys"]) for group in hints["groups"])
    print(f"{placed} settings in {len(hints['groups'])} groups: {HINTS}")
    print(f"Placed by hand (BY_HAND): {', '.join(report['by_hand']) or 'none'}")
    if report["ungrouped"]:
        print(f"In no group (shown under {OTHER}; add them to BY_HAND): {', '.join(report['ungrouped'])}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
