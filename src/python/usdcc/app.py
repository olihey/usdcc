"""usdcc.app: the running usdcc application (docs/done/SCRIPTING.md section 4.1).

``is_embedded()`` tells whether this python runs inside usdcc. Inside it,
``stage_manager()`` and ``undo_manager()`` are the app's own objects; most
scripts use the friendlier usdcc.usd functions instead. With PySide6,
``main_window()`` is the window, ``add_side_panel()`` docks a side panel made
in Python, and ``register_view_panel()`` adds a view panel type
(docs/done/SCRIPTING.md section 8). ``add_menu_action()``, ``add_prim_menu_action()``, ``add_viewport_menu_action()``
and ``connect()`` are how plugins add to the app (docs/done/PLUGINS.md).
``active_viewport_camera()`` is what the viewport looks through;
``viewports()`` and ``active_viewport()`` give ``Viewport``s, whose renderer and
renderer settings a script can read and change. ``version()`` is usdcc's version.
"""

from __future__ import annotations

import json
import math
from typing import TYPE_CHECKING, Any

from usdcc import _plugins

if TYPE_CHECKING:
    from collections.abc import Callable, Iterable
    import os
    from _usdcc_app import StageManager, UndoManager
    from pxr import Gf, Sdf, Usd
    from PySide6 import QtWidgets
    from usdcc.ui import RenderViewPanel, SidePanel, ViewPanel

try:
    import _usdcc_app as _native  # compiled into the app
except ImportError:
    _native = None


def is_embedded() -> bool:
    """True when running inside usdcc (and the app is up)."""
    return _native is not None and _native.is_available()


def _app():
    if _native is None:
        raise RuntimeError("not running inside usdcc")
    return _native


def version() -> str:
    """usdcc's version: "0.2.0" for a release, and for a development build the
    last release, the commits since it and the commit, as in "0.2.0+5.3b70ef2"
    (docs/RELEASE.md section 2)."""
    return _app().version()


def build_features() -> list[tuple[str, str, bool, list[str]]]:
    """The features a build may leave out (docs/in-progress/BUILD_OPTIONS.md), as this one was
    built: a list of (name, label, included, plugin ids), such as
    ("VIEWPORT_BROADCAST", "Viewport Broadcast", True, ["org.usdcc.viewport-broadcast"]).
    A feature that's not included isn't there at all: its plugins are refused from any folder."""
    return [(name, label, included, list(plugins)) for name, label, included, plugins in _app().build_features()]


def is_release_build() -> bool:
    """True for a build made from a release, False for a development build."""
    return _app().is_release_build()


def user_data_folder() -> str:
    """The folder usdcc keeps the user's files in: logs, sessions, workspaces,
    plugins. %LOCALAPPDATA%/usdcc_config on Windows, another under a test profile
    (USDCC_TEST_PROFILE). It may not exist yet. Plugins keep theirs in a subfolder."""
    return _app().user_data_folder()


def stage_manager() -> StageManager:
    """The app's StageManager (see usdcc.usd for working with its stages)."""
    return _app().stage_manager()


def undo_manager() -> UndoManager:
    """The app's UndoManager (see usdcc.usd.edit/undo/redo)."""
    return _app().undo_manager()


_AREAS = ("left", "right", "top", "bottom")


def main_window() -> QtWidgets.QMainWindow:
    """The app's main window, as a PySide6 ``QMainWindow``. Needs PySide6."""
    import shiboken6
    from PySide6 import QtWidgets

    return shiboken6.wrapInstance(_app().main_window_address(), QtWidgets.QMainWindow)


def add_side_panel(panel: SidePanel, area: str = "right", id: str | None = None) -> None:
    """Docks ``panel``, a ``usdcc.ui.SidePanel``, at the window's ``area`` edge
    ("left", "right", "top" or "bottom"), as a tab of a side panel already there,
    and lists it in the View menu.

    The window takes ownership of it. Its object name (the title it was made
    with) is how the saved layout knows it: a panel shown in an earlier session
    goes back where it was then, instead of to ``area``. Give a stable ``id`` to
    use as the object name instead, so that two panels with the same title don't
    clash; a plugin should. Needs PySide6.
    """
    import shiboken6
    from usdcc import ui

    if not isinstance(panel, ui.SidePanel):
        raise TypeError("add_side_panel() needs a usdcc.ui.SidePanel, not %s" % type(panel).__name__)
    if area not in _AREAS:
        raise ValueError("no dock area named %r (%s)" % (area, ", ".join(_AREAS)))
    # Parenting it from Python is what hands it over: from here on PySide
    # leaves deleting it to the window.
    if id is not None:
        panel.setObjectName(id)
    panel.setParent(main_window())
    _app().add_side_panel(shiboken6.getCppPointer(panel)[0], area)
    _plugins.note("Side panel", panel.windowTitle())
    _plugins.track(lambda: _remove_side_panel(panel))


def _remove_side_panel(panel):
    import shiboken6

    if shiboken6.isValid(panel):
        _app().remove_side_panel(shiboken6.getCppPointer(panel)[0])


def register_view_panel(id: str, name: str, cls: type[ViewPanel] | type[RenderViewPanel]) -> None:
    """Makes ``cls`` a view panel type named ``name`` (as the Stages menu shows
    it) with the stable ``id``. ``cls`` is a ``usdcc.ui.ViewPanel`` subclass, or a
    ``usdcc.ui.RenderViewPanel`` subclass for a renderer (docs/done/RENDER_VIEW_PANEL.md).

    Registering an id again replaces that type, so re-running the script that
    registers it picks up changes; panels already open keep their old class.
    The built-in types (``view_panel_types()``) can't be replaced. Needs PySide6.
    """
    from usdcc import ui

    if isinstance(cls, type) and issubclass(cls, ui.RenderViewPanel):
        _app().register_render_view_panel(id, name, cls)
    elif isinstance(cls, type) and issubclass(cls, ui.ViewPanel):
        _app().register_view_panel(id, name, cls)
    else:
        raise TypeError(
            "register_view_panel() needs a usdcc.ui.ViewPanel or usdcc.ui.RenderViewPanel subclass, not %r" % (cls,)
        )
    _plugins.register_panel_class(id, cls)
    _plugins.note("View panel", name)
    _plugins.track(lambda: unregister_view_panel(id))


def unregister_view_panel(id: str) -> bool:
    """Removes a view panel type made in Python. Panels of it that are open stay, and
    say the type is gone. True if there was one."""
    _plugins.forget_panel_class(id)
    return _app().unregister_view_panel(id)


def open_view_panel(id: str, stage: Usd.Stage | None = None) -> Any:
    """Opens a new view panel of type ``id`` showing ``stage`` (a ``Usd.Stage``
    open in the app; by default the current one), tabbed like one opened from
    the Stages menu. Raises RuntimeError if no stage is open.

    Returns the panel's Python object for a type registered from Python, None
    for a built-in one.
    """
    from usdcc import usd

    if stage is None:
        stage = usd.current_stage()
        if stage is None:
            raise RuntimeError("no stage is open to show in a view panel")
    return _app().open_view_panel(id, usd.stage_id(stage))


def view_panel_types() -> list[tuple[str, str]]:
    """The view panel types as (id, name) pairs, built-in ones first."""
    return _app().view_panel_types()


def current_plugin() -> _plugins.Plugin | None:
    """The ``Plugin`` whose ``activate()`` is running, or None."""
    return _plugins.current()


def add_menu_action(path: str, callback: Callable[[], Any], shortcut: str = "", tip: str = "") -> None:
    """Adds an entry to the main menu. ``path`` is "Menu/Action", or
    "Menu/Submenu/Action"; menus that don't exist yet are made, after Create.

    ``callback()`` runs as one undo step, however many stages it edits, named after
    the action. An exception is logged, and the step is kept, marked as failed.
    ``shortcut`` is a key sequence such as "Ctrl+Shift+N". Adding a path again
    replaces its callback. Needs the main window.
    """
    _app().add_menu_action(path, callback, shortcut, tip)
    _plugins.note("Menu action", path)
    _plugins.track(lambda: remove_menu_action(path))


def remove_menu_action(path: str) -> bool:
    """Removes an entry added with ``add_menu_action()``. True if there was one."""
    return _app().remove_menu_action(path)


def add_prim_menu_action(label: str, callback: Callable[[Usd.Stage, list[Sdf.Path], Sdf.Path], Any], applies: Callable[[Usd.Stage, list[Sdf.Path], Sdf.Path], bool] | None = None, id: str | None = None) -> None:
    """Adds an entry to the end of the Outliner's prim menu. "Group/Action" in
    ``label`` makes a submenu. ``id`` says what to replace or remove later (by
    default, the label).

    ``callback(stage, paths, clicked)`` gets the Usd.Stage, the selected Sdf.Paths and
    the right-clicked Sdf.Path, and runs as one undo step. ``applies``, with the same
    arguments, returns whether the entry is in the menu this time.
    """
    from pxr import Sdf
    from usdcc import usd

    def arguments(cache_id, paths, clicked):
        return usd._stage(cache_id), [Sdf.Path(path) for path in paths], Sdf.Path(clicked)

    _app().add_prim_menu_action(
        id or label,
        label,
        lambda *plain: callback(*arguments(*plain)),
        None if applies is None else lambda *plain: bool(applies(*arguments(*plain))),
    )
    _plugins.note("Prim menu action", label)
    _plugins.track(lambda: remove_prim_menu_action(id or label))


def remove_prim_menu_action(id: str) -> None:
    """Removes an entry added with ``add_prim_menu_action()``, by its id or label."""
    _app().remove_prim_menu_action(id)


def add_viewport_menu_action(label: str, callback: Callable[[Viewport], Any], checked: Callable[[Viewport], bool] | None = None, applies: Callable[[Viewport], bool] | None = None, id: str | None = None, enabled: Callable[[Viewport], bool] | None = None) -> None:
    """Adds an entry to the end of every viewport's options menu and tab menu.
    "Group/Action" in ``label`` makes a submenu. ``id`` says what to replace or remove
    later (by default, the label).

    ``callback(viewport)`` gets the ``Viewport`` whose menu it was, and runs as one undo
    step. ``checked(viewport)`` makes the entry checkable, checked when it returns True.
    ``applies(viewport)`` returns whether the entry is in the menu this time, and
    ``enabled(viewport)`` whether it is, or greyed out.
    """
    _app().add_viewport_menu_action(
        id or label,
        label,
        lambda viewport_id: callback(Viewport(viewport_id)),
        None if checked is None else lambda viewport_id: bool(checked(Viewport(viewport_id))),
        None if applies is None else lambda viewport_id: bool(applies(Viewport(viewport_id))),
        None if enabled is None else lambda viewport_id: bool(enabled(Viewport(viewport_id))),
    )
    _plugins.note("Viewport menu action", label)
    _plugins.track(lambda: remove_viewport_menu_action(id or label))


def remove_viewport_menu_action(id: str) -> None:
    """Removes an entry added with ``add_viewport_menu_action()``, by its id or label."""
    _app().remove_viewport_menu_action(id)


class ViewportCamera:
    """What ``active_viewport_camera()`` returns: a viewport's camera as plain values.

    - ``stage``: the Usd.Stage the viewport shows, or None
    - ``transform``: camera-to-world, a Gf.Matrix4d. The camera looks down its -Z
      axis with +Y up, as a UsdGeom.Camera does.
    - ``fov_y``: the vertical field of view in degrees
    - ``aspect``: width / height of the viewport
    - ``near``, ``far``: the clipping range
    """

    __slots__ = ("stage", "transform", "fov_y", "aspect", "near", "far")

    stage: Usd.Stage | None
    transform: Gf.Matrix4d
    fov_y: float
    aspect: float
    near: float
    far: float

    def fov_x(self) -> float:
        """The horizontal field of view in degrees."""
        return math.degrees(2.0 * math.atan(math.tan(math.radians(self.fov_y) / 2.0) * self.aspect))

    def __repr__(self):
        position = self.transform.ExtractTranslation()
        return f"ViewportCamera(position={tuple(position)}, fov_y={self.fov_y:.1f}, aspect={self.aspect:.3f})"


def active_viewport_camera() -> ViewportCamera | None:
    """The camera of the viewport the user last worked in (the last one clicked, or
    else the oldest one open), as a ``ViewportCamera``. None with no viewport open.
    "viewport_camera_changed" (see ``connect()``) says when it changes."""
    from pxr import Gf
    from usdcc import usd

    plain = _app().active_viewport_camera()
    if plain is None:
        return None
    cache_id, matrix, fov_y, aspect, near, far = plain
    camera = ViewportCamera()
    camera.stage = usd._stage(cache_id)
    camera.transform = Gf.Matrix4d(*matrix)
    camera.fov_y = fov_y
    camera.aspect = aspect
    camera.near = near
    camera.far = far
    return camera


class RendererSetting:
    """One of a render delegate's own settings, as ``renderer_settings_info()`` lists them.

    - ``key``: what the delegate takes it by ("ambientOcclusionSamples")
    - ``label``: what it calls it ("Ambient Occlusion Samples")
    - ``type``: "bool", "int", "float", "string" or "choice"
    - ``default``: the delegate's own default
    - ``settings_key``: its app-wide default's key in ``usdcc.settings``
      ("Renderers/HdEmbreeRendererPlugin/ambientOcclusionSamples")
    - ``group``: the group it is shown in, from the renderer's hints ("Light Paths:Max
      Bounces", a group inside another after a colon); "" for a renderer without hints,
      and for all of them while Settings > Renderers > Group settings is off
    - ``help``: what it does, from the hints; "" without, and while that setting is off
    - ``choices``: what a "choice" can be; empty for another type
    - ``option``: True for an option of the renderer that its delegate takes without
      listing it, from the schema its hints name (RenderMan's "ri:hider:minsamples"). A
      viewport hands the delegate one only once it isn't at its default
    """

    __slots__ = ("key", "label", "type", "default", "settings_key", "group", "help", "choices", "option")

    key: str
    label: str
    type: str
    default: Any
    settings_key: str
    group: str
    help: str
    choices: list[str]
    option: bool

    def __repr__(self):
        return f"RendererSetting({self.key!r}, {self.type}, default={self.default!r})"


def renderers() -> dict[str, str]:
    """Every Hydra renderer, as {id: display name}: {"HdStormRendererPlugin": "GL", ...}."""
    return dict(_app().renderers())


def renderer_settings_info(renderer: str) -> list[RendererSetting]:
    """The settings of a renderer (an id from ``renderers()``), as ``RendererSetting``s in its
    order, or group by group for a renderer with hints while Settings > Renderers > Group
    settings is on. Their app-wide defaults are on Settings > Renderers; after this call
    ``usdcc.settings`` can read and change them by ``settings_key``. Raises ValueError for an
    unknown renderer."""
    result = []
    for key, label, type, default, settings_key, group, help, choices, option in _app().renderer_settings_info(renderer):
        setting = RendererSetting()
        setting.key, setting.label, setting.type, setting.default, setting.settings_key = key, label, type, default, settings_key
        setting.group, setting.help, setting.choices, setting.option = group, help, list(choices), option
        result.append(setting)
    return result


def primvar_colorizers() -> dict[str, str]:
    """The ways Color By shows a primvar's values as colours, as {id: label}: the built-in
    "ramp", "categories", "color", "uv" and "direction", and plugins'."""
    return dict(_app().primvar_colorizers())


class ViewportLayer:
    """A renderer drawn over a viewport's own (docs/in-progress/VIEWPORT_LAYERS.md):
    ``Viewport.layers()``, ``Viewport.add_layer()``. It shows the viewport's stage, time and
    camera. Its properties can be set, as the Viewport Layers panel does. Once it's
    removed, every call but ``exists()`` raises ValueError.
    """

    __slots__ = ("_viewport", "_id")

    def __init__(self, viewport: Viewport, id: str) -> None:
        self._viewport = viewport
        self._id = id

    def __eq__(self, other: object) -> bool:
        return isinstance(other, ViewportLayer) and (other._viewport, other._id) == (self._viewport, self._id)

    def __hash__(self) -> int:
        return hash((self._viewport, self._id))

    def __repr__(self):
        if not self.exists():
            return f"ViewportLayer({self._id!r}, removed)"
        return f"ViewportLayer({self._id!r}, {self.name!r}, renderer={self.renderer!r})"

    @property
    def viewport(self) -> Viewport:
        """The viewport it's in."""
        return self._viewport

    @property
    def id(self) -> str:
        """Its own in the viewport, and the same in a session or a duplicate."""
        return self._id

    def exists(self) -> bool:
        return self._viewport.is_open() and self._id in _app().viewport_layers(self._viewport.id)

    def _get(self, key: str) -> Any:
        return _app().viewport_layer(self._viewport.id, self._id)[key]

    def _set(self, **values: Any) -> None:
        _app().edit_viewport_layer(self._viewport.id, self._id, **values)

    @property
    def name(self) -> str:
        """What it's shown as; "" for its renderer's name."""
        return self._get("name")

    @name.setter
    def name(self, name: str) -> None:
        self._set(name=name)

    @property
    def enabled(self) -> bool:
        """Whether it's drawn."""
        return self._get("enabled")

    @enabled.setter
    def enabled(self, on: bool) -> None:
        self._set(enabled=on)

    @property
    def index(self) -> int:
        """Its place in ``Viewport.layers()``, 0 at the bottom. Setting it moves it there, or to
        the nearest place there is."""
        _app().viewport_layer(self._viewport.id, self._id)
        return _app().viewport_layers(self._viewport.id).index(self._id)

    @index.setter
    def index(self, index: int) -> None:
        _app().move_viewport_layer(self._viewport.id, self._id, index)

    @property
    def renderer(self) -> str:
        """Its renderer's id ("HdStormRendererPlugin"). Another one starts without overrides of
        its settings; ValueError for a renderer there isn't."""
        return self._get("renderer")

    @renderer.setter
    def renderer(self, renderer: str) -> None:
        self._set(renderer=renderer)

    @property
    def shading(self) -> str:
        """Its shading mode, which only Storm draws: "smooth", "flat", "wireframeOnShaded",
        "wireframe" or "hiddenLine". Another renderer draws "smooth" whatever it is."""
        return self._get("shading")

    @shading.setter
    def shading(self, shading: str) -> None:
        self._set(shading=shading)

    @property
    def render_pass(self) -> str | None:
        """The path of the RenderPass prim it's drawn as, or None for the full scene."""
        return self._get("render_pass") or None

    @render_pass.setter
    def render_pass(self, path: Sdf.Path | str | None) -> None:
        self._set(render_pass="" if path is None else str(path))

    @property
    def blend(self) -> str:
        """How it goes over what is under it: "over", all of it, or "depthTested", only where it
        isn't behind that."""
        return self._get("blend")

    @blend.setter
    def blend(self, blend: str) -> None:
        self._set(blend=blend)

    @property
    def opacity(self) -> float:
        """0 to 1."""
        return self._get("opacity")

    @opacity.setter
    def opacity(self, opacity: float) -> None:
        self._set(opacity=opacity)

    @property
    def render_scale(self) -> int | None:
        """The size it renders at, in percent of the viewport's (100, 75, 50 or 25), or None for
        the viewport's own render scale."""
        return self._get("render_scale")

    @render_scale.setter
    def render_scale(self, percent: int | None) -> None:
        self._set(render_scale=0 if percent is None else percent)

    @property
    def wait_for_picture(self) -> bool:
        """Whether the viewport shows a frame only once this renderer has drawn it too, so that
        it isn't behind the others while something moves. The viewport is then as slow as this
        renderer, and waits for 5 seconds a frame at most, or for half a second if the renderer
        shows its picture while it refines."""
        return self._get("wait_for_picture")

    @wait_for_picture.setter
    def wait_for_picture(self, on: bool) -> None:
        self._set(wait_for_picture=on)

    def renderer_settings(self) -> dict[str, Any]:
        """What its renderer gets, as {key: value}: the defaults on Settings > Renderers with the
        layer's overrides applied."""
        return dict(_app().viewport_layer_settings(self._viewport.id, self._id))

    def renderer_setting(self, key: str) -> Any:
        """One of ``renderer_settings()``; KeyError if the renderer hasn't it."""
        values = self.renderer_settings()
        if key not in values:
            raise KeyError(f"{self.renderer} has no setting {key!r}")
        return values[key]

    def renderer_setting_overrides(self) -> dict[str, Any]:
        """Only what the layer overrides, as {key: value}."""
        return dict(_app().viewport_layer_overrides(self._viewport.id, self._id))

    def set_renderer_setting(self, key: str, value: bool | int | float | str) -> None:
        """Overrides one setting in this layer; takes and raises what
        ``Viewport.set_renderer_setting()`` does."""
        _app().set_viewport_layer_setting(self._viewport.id, self._id, key, value)

    def reset_renderer_setting(self, key: str | None = None) -> None:
        """Drops the override of ``key``; with no key, all of them."""
        _app().reset_viewport_layer_setting(self._viewport.id, self._id, key or "")

    def renderer_commands(self) -> dict[str, str]:
        """Its renderer's commands, as {name: label}; none before it has drawn, or while it is off."""
        return dict(_app().viewport_renderer_commands(self._viewport.id, self._id))

    def renderer_command_args(self, name: str) -> dict[str, Any]:
        """The arguments one of ``renderer_commands()`` takes, as {name: default}; KeyError if
        the renderer hasn't the command."""
        return dict(_app().viewport_renderer_command_args(self._viewport.id, name, self._id))

    def run_renderer_command(self, name: str, /, **args: bool | int | float | str) -> bool:
        """Runs one of ``renderer_commands()``: ``run_renderer_command("writeSvg",
        file="/tmp/a.svg")``. An argument left out has the renderer's default: nothing asks for
        it, as the menu does. Returns whether it ran and didn't fail. KeyError for an argument
        the command hasn't, TypeError for a value of another type."""
        return _app().run_viewport_renderer_command(self._viewport.id, name, args, self._id)


class Viewport:
    """An open viewport (``viewports()``, ``active_viewport()``). Once it's closed, every call
    but ``is_open()`` raises ValueError.

    Its renderer's own settings (docs/done/VIEWPORT_DISPLAY.md section 7): a viewport uses the
    app-wide defaults on Settings > Renderers, except for what it overrides, per renderer, as
    the Viewport Renderer panel does. Calls about settings take ``renderer=None``, the
    viewport's own renderer, or a renderer's id to work on one it isn't using (its overrides
    apply once it switches to it). A viewport has a renderer once it has drawn, or one has
    been set; until then, name one.
    """

    __slots__ = ("_id",)

    def __init__(self, id: int) -> None:
        self._id = id

    def __eq__(self, other: object) -> bool:
        return isinstance(other, Viewport) and other._id == self._id

    def __hash__(self) -> int:
        return hash(self._id)

    def __repr__(self):
        if not self.is_open():
            return f"Viewport({self._id}, closed)"
        return f"Viewport({self._id}, {self.title()!r}, renderer={self.renderer()!r})"

    @property
    def id(self) -> int:
        """A number for this viewport, never given to another while the app runs."""
        return self._id

    def is_open(self) -> bool:
        return _app().viewport_exists(self._id)

    def title(self) -> str:
        """Its panel's title ("Viewport")."""
        return _app().viewport_title(self._id)

    def stage(self) -> Usd.Stage | None:
        """The Usd.Stage it shows, or None."""
        from usdcc import usd

        return usd._stage(_app().viewport_stage(self._id))

    @property
    def camera(self) -> str | None:
        """The path of the stage camera (a UsdGeom.Camera) it looks through, as a string, or
        None for its own camera (docs/done/VIEWPORT_CAMERA.md). Setting a path looks through that
        camera, as its Camera menu does; None goes back to its own camera, where it was.
        ValueError for a path that isn't a camera of its stage. Navigating in the viewport
        leaves the stage camera, which stays where it is."""
        return _app().viewport_camera(self._id) or None

    @camera.setter
    def camera(self, path: Sdf.Path | str | None) -> None:
        _app().set_viewport_camera(self._id, "" if path is None else str(path))

    def playblast(self, pattern: str | os.PathLike[str], start: float | None = None, end: float | None = None, step: float = 1.0, *, sound: bool = False, codec: str | None = None, quality: str = "medium", bitrate: float | None = None, ffmpeg_options: str = "") -> list[str]:
        """Writes the viewport's picture at each frame from `start` to `end` (the
        stage's playback range by default), `step` apart, to `pattern`: "####" (or
        "<frame>", "$F4") is the frame number, else it goes before the extension;
        PNG, JPEG or TIFF by the extension (docs/done/ANIMATION.md phase 5). Each frame
        is taken once the renderer has converged. The viewport must be on screen. With a
        resolution each picture is the gate alone, at exactly that size; without one it is as
        large as the viewport.
        With `sound` the stage's sound is written too, exactly as long as the frames, to
        a WAV file named as `pattern` is without the number: "shot.wav" for
        "shot.####.png". There is none for a stage without sound or a `step` other
        than 1.

        A `pattern` with .mp4, .mov or .mkv is written as one video, in the stage's frame rate
        and with the sound in it, at any `step`: "shot.mp4". `codec` is "h264", "x264", "hevc" or
        "av1" in an .mp4, "prores422", "prores4444" or "dnxhr" in a .mov and "ffv1" in an .mkv, the
        first of them by default. "x264", "hevc" and "av1" have a `quality`, "low", "medium" or
        "high", or in its place a `bitrate` in Mbit/s, which they keep to by encoding in two passes.
        `ffmpeg_options` replaces the options ffmpeg is given for the picture, such as "-c:v libx264
        -pix_fmt yuv420p -preset slow -crf 18"; "h264" takes none. All but "h264" take an installed
        ffmpeg that has the encoder, and on Linux that one does too.
        Returns the files written, the sound's last; raises RuntimeError when it stops."""
        if start is None or end is None:
            from usdcc import usd
            first, last = usd.playback_range(self.stage())
            start = first if start is None else start
            end = last if end is None else end
        return list(_app().viewport_playblast(self._id, str(pattern), float(start), float(end), float(step), sound, codec or "", quality, float(bitrate or 0.0), ffmpeg_options))

    def grab(self, path: str | os.PathLike[str]) -> bool:
        """Writes the last frame it drew, without its overlays (the grid, gizmos, the HUD), to
        `path`: PNG, JPEG or TIFF by the extension. The viewport's own picture, whatever is
        in front of it on the screen. False before it has drawn, or if the file can't be
        written. A progressive renderer may not be done: see ``is_converged()``."""
        return _app().viewport_grab(self._id, str(path))

    def picture(self, max_side: int = 0) -> bytes | None:
        """What ``grab()`` writes, as the bytes of a PNG, scaled down to ``max_side`` pixels on
        its longer side (0: as it is). None before it has drawn."""
        return _app().viewport_picture(self._id, int(max_side))

    def is_converged(self) -> bool:
        """Whether it has drawn, and its renderer had nothing more to add to the last
        frame: Storm at once, a path tracer when it's done."""
        return _app().viewport_converged(self._id)

    def renderer(self) -> str:
        """Its renderer's id ("HdStormRendererPlugin"), or "" before it has one."""
        return _app().viewport_renderer(self._id)

    def primvar_coloring(self) -> dict[str, Any]:
        """What its geometry is coloured by (docs/done/PRIMVAR_VIEWER.md section 17): a dict of
        ``primvar`` ("" for nothing), ``colorizer`` ("" for the one for its type), ``range``
        (low, high) or None for the stage's, ``component`` (-1 for a vector's length) and
        ``lit``."""
        return dict(_app().viewport_primvar_coloring(self._id))

    def set_primvar_coloring(self, primvar: str | None, colorizer: str = "", range: tuple[float, float] | None = None,
                             component: int = -1, lit: bool = False) -> None:
        """Colours its geometry by a primvar, as Color By in its options menu does; None or ""
        for nothing. ``colorizer`` is one of ``usdcc.app.primvar_colorizers()``' ids ("ramp",
        "categories", "color", "uv", "direction", or a plugin's); "" picks the one for the
        primvar's type."""
        _app().set_viewport_primvar_coloring(self._id, primvar or "", colorizer, None if range is None else (float(range[0]), float(range[1])),
                                             int(component), bool(lit))

    def primvar_visualizations(self) -> dict[str, Any]:
        """What it draws as lines (docs/done/PRIMVAR_VISUALIZERS.md section 9): a dict of ``shown``,
        a list of dicts with ``subject``, ``visualizer``, ``length``, ``scale_by_value``, ``xray``
        and ``mark_flipped``, and ``all_prims`` (every prim that has the subject, rather than the
        selected ones and those under them)."""
        return dict(_app().viewport_primvar_visualizations(self._id))

    def set_primvar_visualizations(self, shown: Iterable[dict[str, Any]], all_prims: bool = False) -> None:
        """Replaces what it draws as lines, as its Visualize menu does: each a dict with
        ``subject`` (a primvar's name, "normals", "faceNormals"), ``visualizer`` (one of
        ``usdcc.primvars.visualizers()``' ids) and optionally ``length`` (0 or left out: 1.5% of
        the size of what it's drawn on), ``scale_by_value``, ``xray`` and ``mark_flipped``. An
        empty list draws nothing."""
        _app().set_viewport_primvar_visualizations(
            self._id,
            [(str(each["subject"]), str(each["visualizer"]), float(each.get("length", 0.0)), bool(each.get("scale_by_value", False)),
              bool(each.get("xray", False)), bool(each.get("mark_flipped", True))) for each in shown],
            bool(all_prims))

    def display_overrides(self) -> dict[str, Any]:
        """Its display options that differ from Settings > Viewport's
        (docs/done/VIEWPORT_DISPLAY.md), as a session keeps them: only those it overrides, e.g.
        ``{"domeLightTextures": False, "complexity": "high"}``."""
        return json.loads(_app().viewport_display_overrides(self._id))

    def set_display_overrides(self, overrides: dict[str, Any]) -> None:
        """Replaces its display overrides, as its options menu and Display dialog set them; a key
        left out follows Settings again. The keys and values are a session's (``display_overrides()``);
        one that doesn't fit is ignored, as when a session loads."""
        _app().set_viewport_display_overrides(self._id, json.dumps(dict(overrides)))

    def renderers(self) -> list[str]:
        """The renderers it can switch to: once it has drawn, those that can render here;
        before, every one Hydra knows."""
        return list(_app().viewport_renderers(self._id))

    def set_renderer(self, renderer: str) -> bool:
        """Switches it to ``renderer`` (an id), as its Renderer menu does. Before it has
        drawn, the renderer it starts with. Returns whether it uses it now; raises
        ValueError for an unknown renderer."""
        return _app().set_viewport_renderer(self._id, renderer)

    def renderer_settings(self, renderer: str | None = None) -> dict[str, Any]:
        """What the renderer gets here, as {key: value}: the defaults with this viewport's
        overrides applied."""
        return dict(_app().viewport_renderer_settings(self._id, renderer or ""))

    def renderer_setting(self, key: str, renderer: str | None = None) -> Any:
        """One of ``renderer_settings()``; KeyError if the renderer hasn't it."""
        values = self.renderer_settings(renderer)
        if key not in values:
            raise KeyError(f"{renderer or self.renderer()} has no setting {key!r}")
        return values[key]

    def renderer_setting_overrides(self, renderer: str | None = None) -> dict[str, Any]:
        """Only what this viewport overrides, as {key: value}."""
        return dict(_app().viewport_renderer_overrides(self._id, renderer or ""))

    def set_renderer_setting(self, key: str, value: bool | int | float | str, renderer: str | None = None) -> None:
        """Overrides one setting in this viewport, as the Viewport Renderer panel does. The
        value is a bool, int, float or str as the setting's type takes it (an int does for a
        float); KeyError for a setting the renderer hasn't, TypeError for a value that
        doesn't fit."""
        _app().set_viewport_renderer_setting(self._id, renderer or "", key, value)

    def reset_renderer_setting(self, key: str | None = None, renderer: str | None = None) -> None:
        """Drops this viewport's override of ``key``, so it follows Settings > Renderers again;
        with no key, all of the renderer's."""
        _app().reset_viewport_renderer_setting(self._id, renderer or "", key or "")

    def renderer_commands(self) -> dict[str, str]:
        """Its renderer's commands, as {name: label}; none before it has drawn."""
        return dict(_app().viewport_renderer_commands(self._id, ""))

    def renderer_command_args(self, name: str) -> dict[str, Any]:
        """The arguments one of ``renderer_commands()`` takes, as {name: default}; KeyError if
        the renderer hasn't the command."""
        return dict(_app().viewport_renderer_command_args(self._id, name, ""))

    def run_renderer_command(self, name: str, /, **args: bool | int | float | str) -> bool:
        """Runs one of ``renderer_commands()``: ``run_renderer_command("writeSvg",
        file="/tmp/a.svg")``. An argument left out has the renderer's default: nothing asks for
        it, as the menu does. Returns whether it ran and didn't fail. KeyError for an argument
        the command hasn't, TypeError for a value of another type."""
        return _app().run_viewport_renderer_command(self._id, name, args, "")

    def layers(self) -> list[ViewportLayer]:
        """The renderers drawn over its own, the one at the bottom first."""
        return [ViewportLayer(self, id) for id in _app().viewport_layers(self._id)]

    def add_layer(self, renderer: str, name: str = "", blend: str = "over") -> ViewportLayer:
        """Draws another renderer over it, on top of the layers there are. ``renderer`` is one of
        ``usdcc.app.renderers()``' ids, else ValueError; ``blend`` is "over" or "depthTested" (see
        ``ViewportLayer.blend``). A Storm layer starts in Hidden Line, any other one in Smooth
        Shaded."""
        return ViewportLayer(self, _app().add_viewport_layer(self._id, renderer, name, blend))

    def remove_layer(self, layer: ViewportLayer | str) -> None:
        """Takes one away, by itself or its id; ValueError if the viewport hasn't it."""
        _app().remove_viewport_layer(self._id, layer.id if isinstance(layer, ViewportLayer) else layer)

    def stage_setups(self) -> list[str]:
        """The paths of the viewport setups its stage has (docs/done/VIEWPORT_IN_STAGE.md):
        ``["/Render/Viewports/Main"]``."""
        return list(_app().viewport_stage_setups(self._id))

    def save_to_stage(self, name: str = "", open_with: bool | None = None) -> str:
        """Saves how it is set up (the camera, the renderer, the layers and their settings) as a
        prim of its stage, as one undo step, and returns the prim's path. ``name`` is a setup's
        name or path, or a new name; "" is the one Save to Stage in its options menu takes.
        ``open_with`` says whether the stage opens with it; None leaves that as it is, but the
        first setup saved without a name is the one it opens with. RuntimeError if the edit
        target can't have it."""
        return _app().save_viewport_to_stage(self._id, name, open_with)

    def load_from_stage(self, name: str = "", free_text: bool = False) -> list[str]:
        """Sets it up as a setup of its stage says, by name or path; "" is the one
        ``save_to_stage()`` would write to. ValueError if there is no such setup. Settings that are
        free text can name files to write or code to load, so they are left out unless
        ``free_text``: returns the attributes left out."""
        return list(_app().load_viewport_from_stage(self._id, name, free_text))

    def use_for_final_render(self) -> str:
        """Gives its renderer and the settings set in it to the stage's final render, as one undo
        step, and returns the path of its RenderSettings prim, made if there is none. That
        renderer's other settings there go back to their defaults, but for free text such as a
        file's name. RuntimeError if the edit target can't have it."""
        return _app().use_viewport_for_final_render(self._id)

    def take_from_final_render(self, free_text: bool = False) -> list[str]:
        """Takes the renderer of the stage's final render and its settings; the stage isn't edited.
        ValueError if it has none, or one that doesn't draw in a viewport. Free text is left out as
        ``load_from_stage()`` does, and returned."""
        return list(_app().take_viewport_from_final_render(self._id, free_text))

    @property
    def base_shown(self) -> bool:
        """Whether its own renderer is drawn under the layers. Without it they lie over the
        background. A viewport without layers always shows it: False raises ValueError then, and
        it's True again once the last layer is removed."""
        return _app().viewport_base_shown(self._id)

    @base_shown.setter
    def base_shown(self, shown: bool) -> None:
        _app().set_viewport_base_shown(self._id, shown)


def viewports() -> list[Viewport]:
    """Every open viewport, oldest first, as ``Viewport``s."""
    return [Viewport(id) for id in _app().viewports()]


def active_viewport() -> Viewport | None:
    """The viewport the user last worked in (the last one clicked, or else the oldest one
    open), as a ``Viewport``; None with no viewport open."""
    id = _app().active_viewport()
    return None if id is None else Viewport(id)


def window_picture(max_side: int = 0) -> bytes | None:
    """The main window with its viewports and the Material Editor's preview, as the bytes of a
    PNG, scaled down to ``max_side`` pixels on its longer side (0: as it is). It draws itself:
    other windows may be in front, and floating panels aren't in it."""
    return _app().window_picture(int(max_side))


def panels() -> list[tuple[str, str, bool]]:
    """Every open panel as (object name, title, whether it is on screen): one that is a tab
    behind another isn't."""
    return _app().panels()


def panel_picture(name: str, max_side: int = 0) -> bytes | None:
    """One panel, by its object name or title, as ``window_picture()`` gives the window. None
    for one that isn't on screen; ValueError when no panel has that name."""
    return _app().panel_picture(name, int(max_side))


def menu_actions() -> list[dict[str, Any]]:
    """The main menu's entries, as dicts: "path" ("File/Save"), "enabled", "checked" (None for
    one that can't be) and "shortcut". They are those the user would see on opening the menus."""
    return _app().menu_actions()


def open_dialog() -> str | None:
    """The title of the dialog that is waiting for the user, or None when there is none."""
    return _app().open_dialog()


class Connection:
    """What ``connect()`` returns. Connections end by themselves when the app quits."""

    def __init__(self, id: int) -> None:
        self._id = id

    def disconnect(self) -> None:
        if self._id is not None:
            _app().disconnect_event(self._id)
            self._id = None


def connect(event: str, callback: Callable[..., Any]) -> Connection:
    """Calls ``callback`` when something happens in the app, until the returned
    ``Connection`` is disconnected. Exceptions are logged.

    - "selection_changed": ``callback(stage, paths)``, with Sdf.Paths
    - "current_stage_changed": ``callback(stage)``, with None when no stage is open
    - "stage_opened": ``callback(stage)``
    - "stage_closed": ``callback(identifier)``, its root layer's, as it's gone by then
    - "stage_edited": ``callback(stage, resynced_paths, changed_info_paths)`` after
      every change to any open stage, whoever made it (a panel, a tool, undo, a
      script), with the Sdf.Paths USD's change notice reports. It is called inside
      that notice: note what changed and act later (e.g. from a QTimer), don't edit
      or save the stage from it
    - "physics_changed": ``callback(stage)`` when a stage's simulation changed: frames
      were cached or cleared, or an edit made the cache stale (``usdcc.physics``)
    - "time_changed": ``callback(stage, time)`` when the time a stage is shown at
      changes: scrubbing, playing, or ``usdcc.usd.set_current_time()``. Many times a
      second while playing, so keep it short
    - "viewport_camera_changed": ``callback(camera)``, a ``ViewportCamera`` or None,
      when the active viewport's camera moves, it shows another stage, or another
      viewport becomes the active one (see ``active_viewport_camera()``)
    - "viewport_renderer_settings_changed": ``callback(viewport)``, a ``Viewport``, when its
      renderer settings change: it switches renderer, a value its renderer gets changes (an
      override, from a script or the Viewport Renderer panel, or a Settings > Renderers
      default it follows), or it overrides another renderer's. Only for a real change: setting
      a value it already has doesn't call it
    """
    from pxr import Sdf
    from usdcc import usd

    if event == "selection_changed":
        plain = lambda cache_id, paths: callback(usd._stage(cache_id), [Sdf.Path(path) for path in paths])
    elif event in ("current_stage_changed", "stage_opened", "physics_changed"):
        plain = lambda cache_id: callback(usd._stage(cache_id))
    elif event == "stage_edited":
        plain = lambda cache_id, resynced, changed: callback(
            usd._stage(cache_id), [Sdf.Path(path) for path in resynced], [Sdf.Path(path) for path in changed]
        )
    elif event == "time_changed":
        plain = lambda cache_id, time: callback(usd._stage(cache_id), time)
    elif event == "viewport_camera_changed":
        plain = lambda: callback(active_viewport_camera())
    elif event == "viewport_renderer_settings_changed":
        plain = lambda id: callback(Viewport(id))
    else:
        plain = callback  # stage_closed; an unknown name raises below
    connection = Connection(_app().connect_event(event, plain))
    _plugins.track(connection.disconnect, callback)
    return connection


def play() -> None:
    """Starts playing the current stage, as the timeline's Play button does: from the
    time shown, over its playback range (``usdcc.usd.playback_range()``). Returns at
    once; the "time_changed" event (``connect()``) follows it."""
    _app().play()


def stop() -> None:
    """Stops playing."""
    _app().stop_playing()


def is_playing() -> bool:
    return _app().is_playing()


def is_simulating() -> bool:
    """Whether playing solves the stage's physics (the timeline's Simulate)."""
    return _app().is_simulating()


def set_simulating(on: bool) -> None:
    """Turns the timeline's Simulate on or off (docs/done/PHYSICS.md): with it on, playing
    past the cached frames solves the next ones first. ``usdcc.physics`` solves
    without playing."""
    _app().set_simulating(bool(on))


def audio_volume() -> int:
    """How loud the timeline plays a stage's sounds, in percent (Settings > Audio)."""
    return _app().audio_volume()


def set_audio_volume(percent: int) -> None:
    """Sets how loud the timeline plays a stage's sounds: 0 to 100. The user's setting, for
    every stage; how loud one sound is among the others is its prim's ``gain``. Raises
    ValueError for another number, and RuntimeError while the setting is locked."""
    if not 0 <= percent <= 100:
        raise ValueError(f"a volume is 0 to 100, not {percent}")
    if not _app().set_audio_volume(int(percent)):
        raise RuntimeError("the volume is locked")


def is_audio_muted() -> bool:
    """Whether the timeline plays without a stage's sounds. It also does in Play Every
    Frame, muted or not."""
    return _app().is_audio_muted()


def set_audio_muted(muted: bool) -> None:
    """Mutes the timeline or has it heard again, as its speaker button does. Raises
    RuntimeError while the setting is locked."""
    if not _app().set_audio_muted(bool(muted)):
        raise RuntimeError("the mute is locked")


def reload_plugin(id: str) -> None:
    """Reloads a plugin, once what's running now has finished, so a plugin's own menu
    action can ask for it (docs/done/PLUGIN_DEV.md). The Plugins panel shows how it went."""
    _app().reload_plugin(id)


# --- Sessions (docs/done/SESSIONS.md) -----------------------------------------


def workspaces() -> list[dict[str, Any]]:
    """The workspaces (docs/done/WORKSPACES.md), in menu order: a dict each with ``id``,
    ``name``, ``group``, ``description``, ``file``, ``source`` (the folder's label) and
    ``missing`` (panel types it names that aren't loaded)."""
    return list(_app().workspaces())


def current_workspace() -> str:
    """The active workspace's id."""
    return _app().current_workspace()


def set_workspace(id: str) -> bool:
    """Switches to the workspace ``id``: KeyError if there's none; False if a panel
    refused to close, and then nothing changed."""
    return _app().set_workspace(id)


def save_workspace(name: str, side_panels: bool = True) -> str:
    """Saves the window's layout as the workspace ``name`` in your workspaces folder,
    replacing one of that name, and makes it the active one. Returns its id."""
    return _app().save_workspace(name, side_panels)


def reload_workspaces() -> None:
    """Reads the workspace folders again."""
    _app().reload_workspaces()


def fit_all_views(selection: bool = True) -> None:
    """Fits every viewport on screen to the selection (else the stage), or with
    ``selection=False`` to the whole stage."""
    _app().fit_all_views(selection)


def sessions() -> list[str]:
    """The saved sessions' names, newest first."""
    return list(_app().sessions())


def current_session() -> str | None:
    """The name of the session last loaded or saved, or None."""
    return _app().current_session() or None


def save_session(name: str) -> None:
    """Saves the app as it is now as the session ``name``, replacing one of that name.
    Unsaved edits to layers aren't in it."""
    _app().save_session(name)


def load_session(name: str | os.PathLike[str], discard_unsaved: bool = False) -> None:
    """Loads a session by name, or a session file by path, replacing the stages, panels
    and Script Editor tabs open now. Raises RuntimeError while layers have unsaved edits
    (unless ``discard_unsaved``), and when the session needs other plugins, which takes
    a restart: load it from File > Sessions for that."""
    _app().load_session(name, discard_unsaved)


def delete_session(name: str) -> None:
    """Moves the session's file to the recycle bin."""
    _app().delete_session(name)


def import_session(path: str | os.PathLike[str], replace: bool = False) -> str:
    """Copies a session file (one someone sent) into the sessions folder and returns
    its name. Raises if one of that name exists, unless ``replace``."""
    return _app().import_session(path, replace)


def export_session(name: str, path: str | os.PathLike[str]) -> None:
    """Writes a copy of the session's file to ``path``, to send to someone."""
    _app().export_session(name, path)


_session_savers = {}
_session_loaders = {}


def _session_key(callback, key):
    key = key or _plugins._owner_of(callback) or (_plugins.current().id if _plugins.current() else None)
    if not key:
        raise ValueError("give a key: the callback isn't from a plugin")
    return key


def on_session_save(callback: Callable[[], Any], key: str | None = None) -> None:
    """Calls ``callback()`` when a session is saved; what it returns (anything that
    converts to JSON) is stored in the session under ``key``, by default the id of the
    plugin the callback is from."""
    key = _session_key(callback, key)
    _session_savers[key] = callback
    _plugins.track(lambda: _session_savers.pop(key, None), callback)


def on_session_load(callback: Callable[[Any], Any], key: str | None = None) -> None:
    """Calls ``callback(data)`` when a session is loaded, with what ``on_session_save``'s
    callback returned for that key, or ``{}`` when the session has nothing for it."""
    key = _session_key(callback, key)
    _session_loaders[key] = callback
    _plugins.track(lambda: _session_loaders.pop(key, None), callback)


def _session_save_data():
    import json

    data = {}
    for key, callback in list(_session_savers.items()):
        try:
            data[key] = callback()
            json.dumps(data[key])
        except Exception as error:
            data.pop(key, None)
            from usdcc import log

            log.log_exception(type(error), error, error.__traceback__, "session", "session:" + key)
    return json.dumps(data)


def _session_load_data(encoded):
    import base64
    import json

    data = json.loads(base64.b64decode(encoded).decode("utf-8")) if encoded else {}
    for key, callback in list(_session_loaders.items()):
        try:
            callback(data.get(key, {}))
        except Exception as error:
            from usdcc import log

            log.log_exception(type(error), error, error.__traceback__, "session", "session:" + key)
    return True
