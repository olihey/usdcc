"""A library: one bucket of the store, laid out like a library folder (docs/ASSET_SERVER.md §1).

For now only what a library can be called. What applies the store's events and a scan to the
index comes with the index.
"""

from __future__ import annotations

import re

# A library's name is its bucket's, and the name in a path: usdcc://show/Props/Crate.usd.
# What both allow: lowercase letters, digits and '-', 3 to 63 of them, not '-' at either end.
_NAME = re.compile(r"[a-z0-9][a-z0-9-]{1,61}[a-z0-9]")

# usdcc://join/... is an invite link of Peers (docs/ASSET_SERVER_IMPLEMENTATION.md §3.1).
RESERVED = frozenset({"join"})


def why_not_a_name(name: str) -> str:
    """Why `name` can't be a library's, as a sentence; empty when it can."""
    if name in RESERVED:
        return f"'{name}' can't be a library's name: usdcc://{name}/… is an invite link of Peers"
    if not _NAME.fullmatch(name):
        return (
            f"'{name}' can't be a library's name: it's 3 to 63 lowercase letters, digits and '-', "
            "and begins and ends with a letter or digit"
        )
    return ""
