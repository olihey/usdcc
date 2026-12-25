"""The application: what every call goes through. The token check, and how a refusal is said.

Every route names what it needs as a dependency: `caller` for a user's token, `reader` for a
library the user may read, `writer` for one they may write to, `admin` for one they run. A
label names the right it needs itself (labels.py), and `root` is for who runs the server. A
route that names none of them answers anyone, and there are five: "/", /ui (the page, which has
nothing of a library in it), /docs, /openapi.json, and /store-events, which has the store's own
token.
"""

from __future__ import annotations

import logging
from collections.abc import AsyncIterator
from contextlib import asynccontextmanager
from dataclasses import dataclass
from typing import Annotated

from fastapi import Depends, FastAPI, Request
from fastapi.exceptions import RequestValidationError
from fastapi.responses import JSONResponse, RedirectResponse
from fastapi.security import HTTPAuthorizationCredentials, HTTPBearer
from starlette.exceptions import HTTPException

from .. import __version__
from ..added import Added, BadAdded
from ..auth import BadUsers, User, Users
from ..labels import LabelLists, LabelRefused
from ..library import Libraries
from ..moves import Moves
from ..removes import Removes
from ..revisions import RevisionRefused, Revisions
from ..store import StoreError

log = logging.getLogger("usdcc_assetserver")

NAME = "usdcc-assetserver"


@dataclass(frozen=True)
class Settings:
    # The token the store sends with its events. Without one, none are taken.
    events_token: str = ""
    # The most entries a folder is answered with whole
    # (docs/in-progress/ASSET_SERVER_IMPLEMENTATION.md §3.5), and the most of a page, and of the
    # files of one /urls.
    folder_limit: int = 1000
    # The server's own address as clients reach it, when a proxy in front makes it another.
    public_url: str = ""
    # The store's name for where it posts its changes, for a library made over the API.
    events: str = ""


class Refusal(Exception):
    """A call that's answered with a status, a code and a sentence for the user."""

    def __init__(self, status: int, code: str, message: str, headers: dict[str, str] | None = None) -> None:
        super().__init__(message)
        self.status = status
        self.code = code
        self.message = message
        self.headers = headers


def problem(status: int, code: str, message: str, headers: dict[str, str] | None = None) -> JSONResponse:
    return JSONResponse({"code": code, "message": message}, status_code=status, headers=headers)


def libraries_of(request: Request) -> Libraries:
    return request.app.state.libraries


def settings_of(request: Request) -> Settings:
    return request.app.state.settings


_bearer = HTTPBearer(auto_error=False, description="A user's token, from `usdcc-assetserver users add`")


def caller(request: Request, sent: Annotated[HTTPAuthorizationCredentials | None, Depends(_bearer)]) -> User:
    """Whose token the call came with."""
    again = {"WWW-Authenticate": "Bearer"}
    if sent is None or not sent.credentials:
        raise Refusal(401, "no_token", "This server needs a token: Authorization: Bearer <token>", again)
    users: Users = request.app.state.users
    user = users.find(sent.credentials)
    if user is None:
        raise Refusal(401, "bad_token", "The token isn't one this server knows. It may have been taken back", again)
    return user


def reader(library: str, request: Request, user: Annotated[User, Depends(caller)]) -> str:
    """The library of the call's path, when the caller may read it."""
    if library not in libraries_of(request).names:
        raise Refusal(404, "no_library", f"This server has no library '{library}'")
    if not user.may(library, "read"):
        raise Refusal(403, "not_allowed", f"'{user.name}' may not read the library '{library}'")
    return library


def writer(library: str, request: Request, user: Annotated[User, Depends(caller)]) -> str:
    """The library of the call's path, when the caller may write to it. Before anything is signed."""
    if library not in libraries_of(request).names:
        raise Refusal(404, "no_library", f"This server has no library '{library}'")
    if not user.may(library, "write"):
        raise Refusal(403, "not_allowed", f"'{user.name}' may not write to the library '{library}'")
    return library


def admin(library: str, request: Request, user: Annotated[User, Depends(caller)]) -> str:
    """The library of the call's path, when the caller runs it."""
    if library not in libraries_of(request).names:
        raise Refusal(404, "no_library", f"This server has no library '{library}'")
    if not user.may(library, "admin"):
        raise Refusal(403, "not_allowed", f"'{user.name}' doesn't run the library '{library}': that needs `admin`")
    return library


def root(user: Annotated[User, Depends(caller)]) -> User:
    """The caller, when they run the server."""
    if not user.runs_the_server:
        raise Refusal(403, "not_allowed", f"'{user.name}' doesn't run this server: that needs `admin` in every library")
    return user


Caller = Annotated[User, Depends(caller)]
Reader = Annotated[str, Depends(reader)]
Writer = Annotated[str, Depends(writer)]
Admin = Annotated[str, Depends(admin)]
Root = Annotated[User, Depends(root)]


def moves_of(request: Request) -> Moves:
    return request.app.state.moves


def removes_of(request: Request) -> Removes:
    return request.app.state.removes


def users_of(request: Request) -> Users:
    return request.app.state.users


def added_of(request: Request) -> Added:
    return request.app.state.added


def revisions_of(request: Request) -> Revisions:
    return request.app.state.revisions


def label_lists_of(request: Request) -> LabelLists:
    return request.app.state.label_lists


def create_app(
    libraries: Libraries, users: Users, settings: Settings | None = None, added: Added | None = None
) -> FastAPI:
    # Here and not at the top: the routes need what's above.
    from . import files, manage, revisions, store_events, uploads, web
    from . import users as logins

    moves, removes = Moves(libraries.store), Removes(libraries.store)

    @asynccontextmanager
    async def lifespan(_: FastAPI) -> AsyncIterator[None]:
        await libraries.start()
        try:
            yield
        finally:
            await moves.stop()
            await removes.stop()
            await libraries.stop()

    app = FastAPI(
        title="usdcc asset server",
        version=__version__,
        description="Libraries of assets in an S3 store, read and written through URLs this server signs.",
        lifespan=lifespan,
    )
    app.state.libraries = libraries
    app.state.users = users
    app.state.settings = settings or Settings()
    app.state.moves = moves
    app.state.removes = removes
    app.state.added = added or Added(None, fixed=libraries.names)
    app.state.revisions = Revisions(libraries.store, libraries.index, clock=libraries.clock)
    app.state.label_lists = LabelLists(libraries.store, libraries.index)

    @app.exception_handler(Refusal)
    async def refused(_: Request, refusal: Refusal) -> JSONResponse:
        return problem(refusal.status, refusal.code, refusal.message, refusal.headers)

    @app.exception_handler(RevisionRefused)
    async def revision_refused(_: Request, refusal: RevisionRefused) -> JSONResponse:
        return problem(refusal.status, refusal.code, refusal.message)

    @app.exception_handler(LabelRefused)
    async def label_refused(_: Request, refusal: LabelRefused) -> JSONResponse:
        return problem(refusal.status, refusal.code, refusal.message)

    @app.exception_handler(BadUsers)
    async def users_refused(_: Request, refusal: BadUsers) -> JSONResponse:
        if refusal.status >= 500:
            # The file's path is the server's own.
            log.error("%s", refusal)
            return problem(refusal.status, refusal.code, "The server can't use its file of users. Its log says why")
        return problem(refusal.status, refusal.code, str(refusal))

    @app.exception_handler(BadAdded)
    async def added_refused(_: Request, refusal: BadAdded) -> JSONResponse:
        log.error("%s", refusal)
        return problem(500, "libraries_file", "The server can't use its file of libraries. Its log says why")

    @app.exception_handler(RequestValidationError)
    async def not_understood(_: Request, failure: RequestValidationError) -> JSONResponse:
        first = failure.errors()[0] if failure.errors() else {}
        where = ".".join(str(part) for part in first.get("loc", ()) if part not in ("body", "query", "path"))
        said = str(first.get("msg", "it isn't what this call takes"))
        return problem(400, "bad_request", f"'{where}': {said}" if where else said)

    @app.exception_handler(HTTPException)
    async def no_such_call(_: Request, failure: HTTPException) -> JSONResponse:
        code = {404: "not_found", 405: "not_this_way"}.get(failure.status_code, "refused")
        return problem(failure.status_code, code, str(failure.detail), dict(failure.headers or {}))

    @app.exception_handler(StoreError)
    async def store_failed(_: Request, failure: StoreError) -> JSONResponse:
        # The store's own words go to the log: they may name a bucket or a key of its own.
        log.warning("The store: %s", failure)
        if failure.status == 0:
            return problem(503, "store_away", "The store behind this server isn't answering")
        return problem(502, "store_refused", "The store behind this server refused what was asked of it")

    @app.exception_handler(Exception)
    async def broke(_: Request, failure: Exception) -> JSONResponse:
        log.exception("A call failed", exc_info=failure)
        return problem(500, "broke", "The server couldn't do that. Its log says why")

    @app.head("/", include_in_schema=False, response_model=None)
    @app.get("/", summary="That a server is here. A browser is sent to its page", response_model=None)
    async def here(request: Request) -> dict[str, str] | RedirectResponse:
        # The store asks HEAD / before it posts its events (docs/in-progress/ASSET_SERVER.md §8.1).
        if request.method == "GET" and "text/html" in request.headers.get("accept", ""):
            # Relative, for a proxy that has the server under a path.
            return RedirectResponse("ui/", status_code=302, headers={"Vary": "Accept"})
        return {"name": NAME, "api": "/api/v1", "page": "/ui/"}

    app.include_router(files.router, prefix="/api/v1")
    app.include_router(uploads.router, prefix="/api/v1")
    app.include_router(revisions.router, prefix="/api/v1")
    app.include_router(logins.router, prefix="/api/v1")
    app.include_router(manage.router, prefix="/api/v1")
    app.include_router(store_events.router)
    app.mount("/ui", web.Page(libraries.store.public_url), name="ui")
    return app
