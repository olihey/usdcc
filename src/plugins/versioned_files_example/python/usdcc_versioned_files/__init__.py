"""An example plugin (docs/done/ASSET_PATH_ACTIONS.md section 5): commands on asset paths, in Python.

For a studio's own share, where a file's versions sit side by side, numbered in their names:
``chair_v003.usda``, ``chair_v004.usda``. No server and no resolver of its own. Every menu of an
asset path (the asset field's, the Layer Editor's, Dependencies', the composition arcs', the
USDA view's and the Open dialog's) gets:

- **Versions/Use Latest Version** and **Versions/Use Previous Version:** the path rewritten
  where it's written, to the newest or the previous version in the file's folder. Each place
  keeps its own spelling (``./chair_v003.usda`` stays relative), and it's one undo step, for
  several Dependencies rows too.
- **Copy as File URL:** ``file:///...``; one line per file for several rows.

What it shows how to do:

- add a command with ``usdcc.assets.add_path_action()``, for local files only (``schemes``),
  where it makes sense (``applies``), greyed with a reason where it can't be done
  (``disabled``);
- rewrite a path with ``ctx.rewrite()``, and say why it couldn't (``ctx.why_not_rewritable()``,
  the refused sites);
- do several files in one go with ``run_many``.

A menu mustn't wait (docs/done/ASSET_PATH_ACTIONS.md section 7): ``disabled`` lists the file's
folder, which is quick on a local disk. On a slow share, do that in ``run`` instead.
"""

from __future__ import annotations

import os
import re
from pathlib import Path
from typing import TYPE_CHECKING, Any

import usdcc.assets

if TYPE_CHECKING:
    from collections.abc import Callable, Sequence

# The version in a file's name: "_v003" (or ".v3", "-V12") right before the extension.
_VERSION = re.compile(r"(?P<before>.*[._-][vV])(?P<number>\d+)(?P<after>\.[^.]+)$")


def split_version(name: str) -> tuple[str, int, str, str] | None:
    """A file name's parts around its version: ("chair_v", 3, "003", ".usda"); None without one."""
    found = _VERSION.match(name)
    if not found:
        return None
    return found["before"], int(found["number"]), found["number"], found["after"]


def versions(file: str | os.PathLike[str]) -> list[tuple[int, str]]:
    """The versions of `file` in its folder, oldest first: (number, digits as written)."""
    path = Path(file)
    parts = split_version(path.name)
    if not parts:
        return []
    before, _, _, after = parts
    found: dict[int, str] = {}
    try:
        names = os.listdir(path.parent)
    except OSError:
        return []
    for name in names:
        other = split_version(name)
        if other and other[0] == before and other[3] == after:
            found.setdefault(other[1], other[2])
    return sorted(found.items())


def with_version(path: str, digits: str) -> str:
    """`path` naming version `digits` instead, spelled as it was otherwise: only the file name's
    number changes."""
    cut = max(path.rfind("/"), path.rfind("\\")) + 1
    parts = split_version(path[cut:])
    if not parts:
        return path
    before, _, _, after = parts
    return path[:cut] + before + digits + after


def _local_file(ctx: Any) -> Path | None:
    return Path(ctx.resolved_path) if ctx.resolved_path and ctx.state == "found" else None


def _target(ctx: Any, newest: bool) -> tuple[str | None, str | None]:
    """The version's digits to switch to, or why there's none."""
    file = _local_file(ctx)
    if file is None:
        return None, "The file can't be found"
    parts = split_version(file.name)
    found = versions(file)
    if not parts or not found:
        return None, "No versions next to it"
    current = parts[1]
    if newest:
        number, digits = found[-1]
        if number <= current:
            return None, f"Already the latest version ({parts[0][-1]}{parts[2]})"
        return digits, None
    earlier = [(number, digits) for number, digits in found if number < current]
    if not earlier:
        return None, "No earlier version"
    return earlier[-1][1], None


def _has_version(ctx: Any) -> bool:
    return split_version(Path(ctx.resolved_path or ctx.asset_path).name) is not None


def _switch(newest: bool) -> tuple[Callable[[Any], object], Callable[[Any], str | None]]:
    def disabled(ctx: Any) -> str | None:
        return ctx.why_not_rewritable() or _target(ctx, newest)[1]

    def run(ctx: Any) -> None:
        digits, why = _target(ctx, newest)
        if digits is None:
            raise RuntimeError(why)
        changed, refused = ctx.rewrite(lambda path: with_version(path, digits))
        if not changed and refused:
            raise RuntimeError(refused[0][-1])  # (kind, layer, prim path, asset path, why)

    return run, disabled


def file_url(ctx: Any) -> str:
    return Path(os.path.abspath(ctx.resolved_path)).as_uri()


def _clipboard(text: str) -> None:
    from PySide6 import QtGui  # only when copying: the rest works without Qt

    QtGui.QGuiApplication.clipboard().setText(text)


def copy_urls(contexts: Sequence[Any]) -> None:
    _clipboard("\n".join(file_url(ctx) for ctx in contexts))


def activate(plugin: Any) -> None:
    # A reload takes them back by itself; deactivate() takes them out when the plugin stops.
    for suffix, label, newest in ((".latest", "Versions/Use Latest Version", True),
                                  (".previous", "Versions/Use Previous Version", False)):
        run, disabled = _switch(newest)
        usdcc.assets.add_path_action(plugin.id + suffix, label, run, applies=_has_version, disabled=disabled,
                                     schemes=[""])
    usdcc.assets.add_path_action(plugin.id + ".copy_url", "Copy as File URL", lambda ctx: copy_urls([ctx]),
                                 applies=lambda ctx: bool(ctx.resolved_path), schemes=[""], run_many=copy_urls)


_COMMANDS = (".latest", ".previous", ".copy_url")


def deactivate(plugin: Any) -> None:
    for suffix in _COMMANDS:
        usdcc.assets.remove_path_action(plugin.id + suffix)
