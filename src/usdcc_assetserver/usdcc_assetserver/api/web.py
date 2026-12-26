"""The server's page, at /ui/ (docs/done/ASSET_SERVER_WEB.md §5.1): the files of ../web, as they are.

The page is one more client of the API and has no call of its own. Its headers say what it may
load: its own files, and what it asks of this server and of the store.
"""

from __future__ import annotations

from pathlib import Path

from starlette.responses import Response
from starlette.staticfiles import StaticFiles
from starlette.types import Scope

FOLDER = Path(__file__).resolve().parent.parent / "web"

# Said here and not asked of the system: Windows may have another program's word for .js, and a
# browser runs no script that's called something else.
_TYPES = {
    ".css": "text/css; charset=utf-8",
    ".html": "text/html; charset=utf-8",
    ".js": "text/javascript; charset=utf-8",
    ".png": "image/png",
    ".svg": "image/svg+xml",
}


class Page(StaticFiles):
    def __init__(self, store: str) -> None:
        """`store` is the store's address as browsers reach it, which the page uploads to."""
        super().__init__(directory=FOLDER, html=True)
        self._headers = {
            "Content-Security-Policy": "; ".join(
                (
                    "default-src 'none'",
                    "script-src 'self'",
                    "worker-src 'self'",
                    "style-src 'self'",
                    "img-src 'self'",
                    f"connect-src 'self' {store}",
                    "base-uri 'none'",
                    "form-action 'none'",
                    "frame-ancestors 'none'",
                )
            ),
            "Referrer-Policy": "no-referrer",
            "X-Content-Type-Options": "nosniff",
            # Asked again each time, by its ETag: a server that was updated has another page.
            "Cache-Control": "no-cache",
        }

    async def get_response(self, path: str, scope: Scope) -> Response:
        response = await super().get_response(path, scope)
        response.headers.update(self._headers)
        kind = _TYPES.get(Path(getattr(response, "path", "")).suffix)
        if kind:
            response.headers["content-type"] = kind
        return response
