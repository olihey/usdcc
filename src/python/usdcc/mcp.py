"""usdcc.mcp: the tools an AI client can use in this usdcc (docs/in-progress/MCP.md).

A tool is a Python function. The client is told its name, its docstring and its parameters,
from the signature::

    from typing import Annotated
    import usdcc.mcp

    @usdcc.mcp.tool(read_only=True)
    def count_lights(under: Annotated[str, "A prim's path"] = "/", stage: int | None = None):
        \"\"\"How many lights there are under a prim.\"\"\"
        ...

It runs on the main thread, one call at a time, and returns something JSON can hold, a str,
an ``Image``, or a list with ``Image``s in it. What it raises is what the client gets to read:
the traceback, or for a ``ToolError`` only its message.

A tool that isn't ``read_only`` is one undo step on each stage it changes, named "AI: " and
what it does: its ``description`` parameter if it has one, else its name. It is offered only
where the user gives clients Full access; otherwise it is neither listed nor run. Clients connect
only once the user has turned them on, in Settings > AI or with ``--mcp``.
"""

from __future__ import annotations

import base64
import inspect
import json
import math
import traceback
import types
import typing
from typing import TYPE_CHECKING, Any

from usdcc import _plugins

if TYPE_CHECKING:
    from collections.abc import Callable

_tools = {}  # name: _Tool, in the order they were added
_built_in = set()  # the names of usdcc's own, which nothing replaces
_listener = None  # the server's: gets every tool as JSON when one comes or goes


class ToolError(Exception):
    """A tool's way to say what is wrong with a call: the client gets the message, without a
    traceback."""


class Image:
    """A picture a tool returns: ``data`` is the file's bytes, in the format ``mime_type`` names."""

    def __init__(self, data: bytes, mime_type: str = "image/png") -> None:
        self.data = data
        self.mime_type = mime_type


class _MenuAction:
    """What a tool returns to have the server trigger a main menu entry, once the tool has ended:
    the entry can open a dialog, which must hold up no Python and none of the client's calls."""

    def __init__(self, path, step):
        self.path = path
        self.step = step


class _Tool:
    def __init__(self, function, read_only, step=None, open_world=False):
        self.function = function
        self.read_only = read_only
        self.step = step or self._step  # gets the arguments; its undo step's name, or None for no step
        self.open_world = open_world  # it can reach what isn't in the app
        self.name = function.__name__
        self.parameters = _parameters(function)

    def _step(self, arguments):
        says = arguments.get("description") if "description" in self.parameters else None
        return says if isinstance(says, str) and says.strip() else self.title()

    def title(self):
        return self.name.replace("_", " ").capitalize()

    def described(self):
        """The tool as MCP's tools/list has it."""
        return {
            "name": self.name,
            "title": self.title(),
            "description": inspect.getdoc(self.function) or "",
            "inputSchema": {
                "type": "object",
                "properties": {name: parameter.schema for name, parameter in self.parameters.items()},
                "required": [name for name, parameter in self.parameters.items() if parameter.required],
                "additionalProperties": False,
            },
            "annotations": {"readOnlyHint": self.read_only, "destructiveHint": not self.read_only, "openWorldHint": self.open_world},
        }


class _Parameter:
    def __init__(self, schema, optional, required):
        self.schema = schema
        self.optional = optional  # None is a value it takes
        self.required = required


_JSON_TYPES = {str: "string", bool: "boolean", int: "integer", float: "number", dict: "object", list: "array"}


def _schema(hint, where):
    """What a parameter's annotation says, as (JSON schema, whether it can be None)."""
    if typing.get_origin(hint) is typing.Annotated:
        schema, optional = _schema(hint.__origin__, where)
        for text in hint.__metadata__:
            if isinstance(text, str):
                schema["description"] = text
        return schema, optional
    if typing.get_origin(hint) in (typing.Union, types.UnionType):
        members = [member for member in typing.get_args(hint) if member is not type(None)]
        if len(members) == 1:
            return _schema(members[0], where)[0], True
    if typing.get_origin(hint) is typing.Literal:
        choices = list(typing.get_args(hint))
        if all(isinstance(choice, str) for choice in choices):
            return {"type": "string", "enum": choices}, False
    if typing.get_origin(hint) is list:
        return {"type": "array", "items": _schema(typing.get_args(hint)[0], where)[0]}, False
    kind = _JSON_TYPES.get(typing.get_origin(hint) or hint)
    if kind is None:
        raise TypeError("%s has no type a client could be told: %r" % (where, hint))
    return {"type": kind}, False


def _parameters(function):
    hints = typing.get_type_hints(function, include_extras=True)
    parameters = {}
    for name, parameter in inspect.signature(function).parameters.items():
        where = "%s()'s parameter %s" % (function.__name__, name)
        if parameter.kind not in (parameter.POSITIONAL_OR_KEYWORD, parameter.KEYWORD_ONLY):
            raise TypeError("%s can't be named by a client" % where)
        if name not in hints:
            raise TypeError("%s has no annotation" % where)
        schema, optional = _schema(hints[name], where)
        required = parameter.default is parameter.empty
        if not required and parameter.default is not None:
            schema["default"] = parameter.default
        parameters[name] = _Parameter(schema, optional or parameter.default is None, required)
    return parameters


def tool(function: Callable[..., Any] | None = None, *, read_only: bool = False) -> Any:
    """Makes a function a tool, named as the function is: ``@tool`` or ``@tool(read_only=True)``.

    Its docstring is what the client's model reads to know when to use it. Every parameter
    needs an annotation: str, int, float, bool, dict, a list of one of these, a ``Literal`` of
    strings, or one of them ``| None``. ``Annotated[int, "..."]`` describes it. ``read_only``
    says that it changes nothing: no stage, no file, nothing in the app.

    One with an int parameter ``timeout_s`` is stopped after that many seconds: a
    KeyboardInterrupt is raised in it, between two Python instructions. Give it a default.

    A name that's there already is replaced, except usdcc's own tools. A plugin's tools go
    when it reloads.
    """

    def add(function):
        added = _Tool(function, read_only)
        if added.name in _built_in:
            raise ValueError("%s is one of usdcc's own tools" % added.name)
        _tools[added.name] = added
        _plugins.note("AI tool", added.name if read_only else "%s (needs Full access)" % added.name)
        _tell()

        def remove():
            if _tools.get(added.name) is added:
                remove_tool(added.name)

        _plugins.track(remove, function)
        return function

    return add if function is None else add(function)


def tools() -> list[str]:
    """The names of the tools there are, usdcc's own first once clients can connect. Those that
    aren't read-only are listed here too, whether or not clients get them."""
    return list(_tools)


def remove_tool(name: str) -> bool:
    """Removes a tool made with ``tool()``. True if there was one; usdcc's own stay."""
    if name in _built_in or _tools.pop(name, None) is None:
        return False
    _tell()
    return True


# --- For the server (src/cpp/mcp) --------------------------------------------


def _tell():
    if _listener is not None:
        _listener(json.dumps([each.described() for each in _tools.values()]))


def _listen(listener):
    """Gives `listener` the tools, now and when they change; None ends it."""
    global _listener
    _listener = listener
    if listener is None:
        if _built_in:
            from usdcc import _mcp_tools

            _mcp_tools.forget_variables()
        return
    _add_built_in()
    _tell()


def _add_built_in():
    if _built_in:
        return
    from usdcc import _mcp_tools

    added = {}
    for function in _mcp_tools.TOOLS:
        added[function.__name__] = _Tool(function, True)
    for function, step in _mcp_tools.EDITING_TOOLS:
        added[function.__name__] = _Tool(function, False, step, function is _mcp_tools.run_python)
    others = {name: each for name, each in _tools.items() if name not in added}
    _tools.clear()
    _tools.update(added)
    _tools.update(others)
    _built_in.update(added)


def _matches(value, schema):
    kind = schema["type"]
    if kind == "array":
        return isinstance(value, list) and all(_matches(each, schema.get("items", {"type": "any"})) for each in value)
    if kind == "string":
        return isinstance(value, str) and value in schema.get("enum", [value])
    if kind == "boolean":
        return isinstance(value, bool)
    if kind == "integer":
        return not isinstance(value, bool) and (isinstance(value, int) or (isinstance(value, float) and value.is_integer()))
    if kind == "number":
        return isinstance(value, (int, float)) and not isinstance(value, bool)
    return isinstance(value, dict) if kind == "object" else True


def _checked(tool, arguments):
    """The arguments as the function takes them, or a ToolError that says what they should be."""
    checked = {}
    for name, value in arguments.items():
        parameter = tool.parameters.get(name)
        if parameter is None:
            raise ToolError("%s has no parameter %r. It has: %s" % (tool.name, name, ", ".join(tool.parameters) or "none"))
        if value is None and parameter.optional:
            checked[name] = None
            continue
        if not _matches(value, parameter.schema):
            expected = parameter.schema["type"]
            if "enum" in parameter.schema:
                expected = "one of " + ", ".join(parameter.schema["enum"])
            raise ToolError("%s is %s, not %s" % (name, expected, json.dumps(value)[:100]))
        kind = parameter.schema["type"]
        checked[name] = int(value) if kind == "integer" else float(value) if kind == "number" else value
    missing = [name for name, parameter in tool.parameters.items() if parameter.required and name not in checked]
    if missing:
        raise ToolError("%s needs %s" % (tool.name, ", ".join(missing)))
    return checked


def _plain(value):
    """`value` with what JSON has no word for, NaN and the infinities, as text."""
    if isinstance(value, float) and not math.isfinite(value):
        return str(value)
    if isinstance(value, dict):
        return {str(key): _plain(each) for key, each in value.items()}
    if isinstance(value, (list, tuple)):
        return [_plain(each) for each in value]
    return value


def _content(value):
    if isinstance(value, Image):
        return [{"type": "image", "data": base64.b64encode(value.data).decode("ascii"), "mimeType": value.mime_type}]
    if isinstance(value, (list, tuple)) and any(isinstance(each, Image) for each in value):
        return [content for each in value for content in _content(each)]
    if isinstance(value, str):
        return [{"type": "text", "text": value}]
    return [{"type": "text", "text": json.dumps(_plain(value), ensure_ascii=False)}]


def _offered(name, full):
    tool = _tools.get(name)
    if tool is None or not (tool.read_only or full):
        raise ToolError("there is no tool %s" % name)
    return tool


def _step(name, arguments, full):
    """The name of the undo step that a call with `arguments`, JSON text, is; None when it is
    none: a tool that only reads, or undoes."""
    try:
        tool = _offered(name, full)
        step = None if tool.read_only else tool.step(json.loads(arguments))
    except Exception:  # noqa: BLE001 the call itself says what is wrong
        return None
    return _step_name(step) if step else None


def _step_name(text):
    return "AI: " + " ".join(text.split())[:80]


def _call(name, arguments, full):
    """Runs a tool with `arguments`, JSON text: the result of MCP's tools/call, as JSON text.
    ``full``: also one that isn't read-only."""
    try:
        tool = _offered(name, full)
        value = tool.function(**_checked(tool, json.loads(arguments)))
        if isinstance(value, _MenuAction) and not tool.read_only:
            return json.dumps({"content": [], "isError": False, "menuAction": {"path": value.path, "step": _step_name(value.step)}})
        # An editing call has a report of its own, so nothing says nothing.
        result = {"content": [] if value is None and not tool.read_only else _content(value), "isError": False}
    except ToolError as error:
        result = {"content": [{"type": "text", "text": str(error)}], "isError": True}
    except (Exception, SystemExit, KeyboardInterrupt) as error:
        # Without this function's own frame.
        text = "".join(traceback.format_exception(type(error), error, error.__traceback__.tb_next))
        result = {"content": [{"type": "text", "text": text}], "isError": True}
    return json.dumps(result)
