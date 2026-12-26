"""The logins over the API (docs/done/ASSET_SERVER_WEB.md §5.4): what `usdcc-assetserver users` does, and
rights changed without a new token, and one token taken back. All of it for who runs the server.
"""

from __future__ import annotations

import asyncio
import logging

from fastapi import APIRouter, Request, Response

from ..auth import EVERY, User
from ..library import why_not_a_name
from . import models
from .app import Refusal, Root, users_of

log = logging.getLogger("usdcc_assetserver")

router = APIRouter()

_REFUSALS = {status: {"model": models.Problem} for status in (400, 401, 403, 404, 409)}


def _said(user: User) -> models.UserInfo:
    return models.UserInfo(
        name=user.name,
        libraries={library: sorted(rights) for library, rights in sorted(user.libraries.items())},
        tokens=[models.TokenInfo(id=token.id, made=token.made, note=token.note) for token in user.held],
    )


def _libraries(asked: dict[str, list[str]]) -> dict[str, list[str]]:
    for name in asked:
        refusal = "" if name == EVERY else why_not_a_name(name)
        if refusal:
            raise Refusal(400, "bad_request", refusal)
    return asked


@router.get("/users", summary="The users, what each may do, and their tokens", responses=_REFUSALS)
async def listed(request: Request, _: Root) -> models.UserList:
    return models.UserList(users=[_said(user) for user in await asyncio.to_thread(users_of(request).all)])


@router.post(
    "/users",
    summary="A new user, with their first token",
    description="The token is answered this once. `409 exists` for a name that's taken.",
    status_code=201,
    responses=_REFUSALS,
)
async def create(request: Request, by: Root, asked: models.NewUser) -> models.NewToken:
    token = await asyncio.to_thread(users_of(request).create, asked.name, _libraries(asked.libraries), asked.note)
    log.info("'%s' made the user '%s'", by.name, asked.name)
    return models.NewToken(user=asked.name, token=token)


@router.put(
    "/users/{name}/libraries",
    summary="Sets what a user may do",
    description=(
        "All of it, library by library. `409 last_admin` when nobody would be left who runs the server: this is "
        "so for the calls that take something away too."
    ),
    status_code=204,
    responses=_REFUSALS,
)
async def set_rights(request: Request, by: Root, name: str, asked: models.RightsRequest) -> Response:
    await asyncio.to_thread(users_of(request).set_rights, name, _libraries(asked.libraries))
    log.info("'%s' changed what '%s' may do", by.name, name)
    return Response(status_code=204)


@router.post("/users/{name}/tokens", summary="One token more for a user", status_code=201, responses=_REFUSALS)
async def add_token(request: Request, by: Root, name: str, asked: models.TokenRequest) -> models.NewToken:
    token = await asyncio.to_thread(users_of(request).add_token, name, asked.note)
    log.info("'%s' made a token for '%s'", by.name, name)
    return models.NewToken(user=name, token=token)


@router.delete(
    "/users/{name}/tokens/{token}",
    summary="Takes back one token",
    description="By its `id`. It opens nothing from then on; a URL of the store's it was given is good until it ends.",
    status_code=204,
    responses=_REFUSALS,
)
async def remove_token(request: Request, by: Root, name: str, token: str) -> Response:
    await asyncio.to_thread(users_of(request).remove_token, name, token)
    log.info("'%s' took back the token %s of '%s'", by.name, token, name)
    return Response(status_code=204)


@router.delete("/users/{name}", summary="Removes a user and their tokens", status_code=204, responses=_REFUSALS)
async def remove(request: Request, by: Root, name: str) -> Response:
    await asyncio.to_thread(users_of(request).remove_user, name)
    log.info("'%s' removed the user '%s'", by.name, name)
    return Response(status_code=204)
