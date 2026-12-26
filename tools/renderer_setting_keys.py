"""The settings a render delegate lists in usdcc, written as the keys its renderer hints are
checked against (docs/done/RENDERER_HINTS.md section 6). Run inside usdcc, which has the renderer:

    RS_RENDERER=HdArnoldRendererPlugin RS_OUT=test_data/arnold/renderer_setting_keys.json \\
        RS_SOURCE="hdArnold of arnold-usd 7.5.4.2" usdcc --script tools/renderer_setting_keys.py

With RS_HINTS=<hints file> it also says what the hints and the list don't agree on: the
settings in no group, and the keys of the hints that name nothing. The app quits when it
is done; RS_OUT.log holds what a script can't print.
"""

import fnmatch
import json
import os
import traceback

RENDERER = os.environ.get("RS_RENDERER", "")
OUT = os.environ.get("RS_OUT", "renderer_setting_keys.json")
lines = []
try:
    import usdcc.app as app

    keys = [setting.key for setting in app.renderer_settings_info(RENDERER)]
    if not keys:
        raise RuntimeError(f"{RENDERER} lists no settings: is the renderer on, and not in use by a viewport?")
    source = os.environ.get("RS_SOURCE", RENDERER) + ", as usdcc lists it (tools/renderer_setting_keys.py)"
    with open(OUT, "w", encoding="utf-8", newline="\n") as file:
        json.dump({"source": source, "keys": keys}, file, indent=2)
        file.write("\n")
    lines.append(f"{len(keys)} settings of {RENDERER} in {OUT}")
    if os.environ.get("RS_HINTS"):
        with open(os.environ["RS_HINTS"], encoding="utf-8") as file:
            hints = json.load(file)
        patterns = [(group["name"], pattern) for group in hints.get("groups", []) for pattern in group.get("keys", [])]
        ungrouped = [key for key in keys if not any(fnmatch.fnmatchcase(key, pattern) for _, pattern in patterns)]
        unused = [f"{name}: {pattern}" for name, pattern in patterns if not fnmatch.filter(keys, pattern)]
        unused += [f"settings: {key}" for key in hints.get("settings", {}) if key not in keys]
        lines.append("In no group: " + (", ".join(ungrouped) or "none"))
        lines.append("Name nothing: " + (", ".join(unused) or "none"))
except Exception:
    lines.append(traceback.format_exc())
with open(OUT + ".log", "w", encoding="utf-8") as file:
    file.write("\n".join(lines) + "\n")

from PySide6.QtCore import QTimer  # noqa: E402
from PySide6.QtWidgets import QApplication  # noqa: E402

QTimer.singleShot(0, QApplication.quit)
