"""usdcc.render: final-frame renders (docs/done/FINAL_RENDER.md).

    import usdcc.render as render
    job = render.render_frame()                         # the current stage, the frame shown
    job = render.render_animation(stage, settings="/Render/Settings")
    for j in render.jobs():
        print(j.id, j.status, f"{j.progress:.0%}", j.files)
    for path in render.render_passes(stage):            # a job for each render pass
        render.render_animation(stage, render_pass=path)

A render takes its settings from the stage's RenderSettings prim (the one named by the
stage's renderSettingsPrimPath metadata, else the first, else Settings > Final Render's
defaults), and is queued: the calls return at once, and the Render Queue shows it.

A plugin adds a renderer of its own by subclassing ``FinalRenderer`` and calling
``register_renderer()`` (docs/done/FINAL_RENDER.md section 6.1):

    class MyRenderer(render.FinalRenderer):
        id = "com.example.my-renderer"
        name = "My Renderer"
        namespaces = ("my",)

        def settings_schema(self):
            return [render.setting("my:samples", "Samples", "int", 64, minimum=1, maximum=4096)]

        def start(self, task):
            scene = task.export_scene()      # the task's USD file, with its RenderSettings
            ...                              # render it; later:
            task.finished({"color": qimage})  # a float QImage per AOV

    render.register_renderer(MyRenderer())

Needs the running app.
"""

from __future__ import annotations

from typing import TYPE_CHECKING, Any

if TYPE_CHECKING:
    from collections.abc import Iterable
    from pxr import Sdf, Usd
    from PySide6 import QtGui

try:
    import _usdcc_app as _native  # compiled into the app
except ImportError:
    _native = None


def _app():
    if _native is None:
        raise RuntimeError("usdcc.render needs the running usdcc app")
    return _native


class Renderer:
    """A final renderer: ``id``, ``name``, ``problem`` (why it can't render here, or "") and
    ``tiles`` (whether it renders a tile on its own)."""

    __slots__ = ("id", "name", "problem", "tiles")

    id: str
    name: str
    problem: str
    tiles: bool

    def __repr__(self):
        return f"Renderer({self.id!r}, {self.name!r})"


class Job:
    """A render job, as it was when ``jobs()`` was called: ``id``, ``title``, ``renderer``,
    ``status`` ("queued", "running", "done", "failed" or "cancelled"), ``progress`` (0 to 1),
    ``frames``, ``files`` (written so far) and ``error``; ``queue``, the render queue server's
    name for a job sent to one (Render on: Queue), else "". A queue's job is "queued" until the
    queue starts it, "failed" when the queue refused it, and its ``files`` are those fetched
    here: none when the queue writes them to a shared path."""

    __slots__ = ("id", "title", "renderer", "status", "progress", "frames", "files", "error", "queue")

    id: str
    title: str
    renderer: str
    status: str
    progress: float
    frames: list[float]
    files: list[str]
    error: str
    queue: str

    def __repr__(self):
        return f"Job({self.id!r}, {self.status!r}, {self.progress:.0%})"


def renderers() -> list[Renderer]:
    """The final renderers there are: every Hydra delegate, and those plugins add."""
    result = []
    for id, name, problem, tiles in _app().final_renderers():
        renderer = Renderer()
        renderer.id, renderer.name, renderer.problem, renderer.tiles = id, name, problem, tiles
        result.append(renderer)
    return result


def _submit(stage, settings, animation, renderer, render_pass):
    from usdcc import usd

    if stage is None:
        stage = usd.current_stage()
        if stage is None:
            raise RuntimeError("no stage is open to render")
    return _app().submit_render(usd.stage_id(stage), str(settings or ""), animation, renderer or "", str(render_pass or ""))


def render_passes(stage: Usd.Stage | None = None) -> list[Sdf.Path]:
    """The paths of the ``RenderPass`` prims of ``stage`` (the current one by default) that this
    stage renders: not those with a ``fileName``, which another program does."""
    from pxr import UsdRender

    from usdcc import usd

    if stage is None:
        stage = usd.current_stage()
        if stage is None:
            raise RuntimeError("no stage is open")
    passes = (UsdRender.Pass(prim) for prim in stage.Traverse() if prim.IsA(UsdRender.Pass))
    return [p.GetPath() for p in passes if not (p.GetFileNameAttr().Get() or "")]


def render_frame(
    stage: Usd.Stage | None = None,
    settings: Sdf.Path | str | None = None,
    renderer: str | None = None,
    render_pass: Sdf.Path | str | None = None,
) -> str:
    """Queues the frame ``stage`` (a ``Usd.Stage`` open in the app; the current one by default)
    shows, with its RenderSettings prim ``settings`` (a path; its default by default), and
    returns the job's id. ``renderer`` renders with another renderer than the prim's.
    ``render_pass`` renders a RenderPass prim (a path), with its own settings and renderer unless
    they are given here; what a renderer doesn't support of it is ignored. Raises RuntimeError,
    saying why, when it can't (no camera, the renderer can't render here, no such pass)."""
    return _submit(stage, settings, False, renderer, render_pass)


def render_animation(
    stage: Usd.Stage | None = None,
    settings: Sdf.Path | str | None = None,
    renderer: str | None = None,
    render_pass: Sdf.Path | str | None = None,
) -> str:
    """As ``render_frame()``, for the render settings' frame range (the stage's without one)."""
    return _submit(stage, settings, True, renderer, render_pass)


def jobs() -> list[Job]:
    """The Render Queue's jobs, oldest first, then those sent to render queue servers."""
    result = []
    for id, title, renderer, status, progress, frames, files, error, queue in _app().render_jobs():
        job = Job()
        job.id, job.title, job.renderer, job.status = id, title, renderer, status
        job.progress, job.frames, job.files, job.error = progress, list(frames), list(files), error
        job.queue = queue
        result.append(job)
    return result


def job(id: str) -> Job | None:
    """The job with ``id``, or None."""
    return next((j for j in jobs() if j.id == id), None)


def cancel(id: str) -> None:
    """Stops a queued or running job; frames already written stay. A job sent to a queue
    server is cancelled there, once the queue has queued it."""
    _app().cancel_render(id)


# --- Renderers from Python (docs/done/FINAL_RENDER.md section 6.1).


# Settings that mean the same to every renderer that has them (docs/done/FINAL_RENDER.md section 2.2), for
# setting(role=...): samples per pixel at most, the noise to stop refining at, ray depth at most,
# and seconds at most. Each is kept on the RenderSettings prim as usdcc:render:<role>.
ROLES = ("samples", "noiseThreshold", "maxBounces", "timeLimit")


def setting(attribute: str, label: str, type: str = "float", default: Any = None, group: str = "", help: str = "", minimum: float | None = None, maximum: float | None = None,
            choices: Iterable[Any] | None = None, key: str | None = None, role: str | None = None,
            role_scale: float = 1.0) -> dict[str, Any]:
    """One entry of ``FinalRenderer.settings_schema()``: the attribute on the RenderSettings prim
    ("my:samples"), its label, its type ("bool", "int", "float", "string", "choice" or "color", an
    (r, g, b) tuple), its default, and what ``task.settings`` has it by (``key``, the attribute by
    default).

    ``role``, one of ``ROLES``, says other renderers have this setting too: when the prim doesn't
    set the attribute, the role's value (usdcc:render:<role>) is taken, and saving a render view
    panel's settings writes both. ``role_scale`` is how many of the role's units one of the
    setting's is: 60 for minutes, as a role's time is in seconds."""
    if role is not None and role not in ROLES:
        raise ValueError("%r isn't a role: one of %s" % (role, ", ".join(ROLES)))
    return {"attribute": attribute, "label": label, "type": type, "default": default, "group": group,
            "help": help, "minimum": minimum, "maximum": maximum, "choices": choices, "key": key,
            "role": role, "role_scale": role_scale}


class Scene:
    """What ``Task.export_scene()`` wrote: ``file``, and the paths of its ``settings``,
    ``product`` and ``camera`` prims."""

    __slots__ = ("file", "settings", "product", "camera")

    file: str
    settings: str
    product: str
    camera: str

    def __repr__(self):
        return f"Scene({self.file!r})"


class Task:
    """One task: a frame of a job, or a tile of one.

    - ``frame``, ``resolution`` (width, height) and ``pixel_aspect``;
    - ``region``: (x, y, width, height) of the image to render, in pixels from the top left; the
      whole image unless the job has tiles;
    - ``camera`` and ``render_settings``: prim paths;
    - ``render_pass``: the path of the RenderPass prim to render, "" for none;
    - ``aovs``: (name, source name, USD type) of each RenderVar;
    - ``settings``: the renderer's settings that are authored, by key;
    - ``time_limit``: seconds, 0 for until it's done.

    Report with ``progress()``, then ``finished()`` or ``failed()``, once, on the UI thread.
    ``active`` is False once it has ended or was cancelled."""

    frame: float
    resolution: tuple[int, int]
    pixel_aspect: float
    region: tuple[int, int, int, int]
    camera: str
    render_settings: str
    render_pass: str
    aovs: list[tuple[str, str, str]]
    settings: dict[str, Any]
    time_limit: float
    active: bool

    def __init__(self, native: Any) -> None:
        self._native = native

    def __getattr__(self, name: str) -> Any:
        return getattr(self._native, name)

    def export_scene(self) -> Scene:
        """Writes the task's scene, a .usdc in a folder that goes with the task: the job's stage
        with its RenderSettings prim, and the task's camera, resolution, tile (dataWindowNDC) and
        frame (the start and end time code) on it. Returns a ``Scene``."""
        scene = Scene()
        scene.file, scene.settings, scene.product, scene.camera = self._native.export_scene()
        return scene

    def progress(self, fraction: float, state: str = "") -> None:
        """How far it is, 0 to 1 (negative when it can't tell), and what it's doing."""
        self._native.progress(float(fraction), str(state))

    def finished(self, images: dict[str, QtGui.QImage]) -> None:
        """Done: ``images`` maps each AOV's name to a float QImage (Format_RGBA32FPx4 or
        RGBA16FPx4, linear), of the region's size or of the whole image."""
        import shiboken6
        from PySide6 import QtGui

        # C++ reads each address as a QImage: anything else would be misread, not refused.
        for name, image in images.items():
            if not isinstance(image, QtGui.QImage):
                raise TypeError("finished() needs a QImage for %r, not %s" % (name, type(image).__name__))
        self._native.finished({name: shiboken6.getCppPointer(image)[0] for name, image in images.items()})

    def failed(self, error: object) -> None:
        self._native.failed(str(error))


class FinalRenderer:
    """A renderer for final renders. Subclass it, set ``id``, ``name`` and ``namespaces`` (where
    its settings are on a RenderSettings prim), and ``tiles`` if it can render a region, and
    implement ``start()``. ``aov_names`` are the AOVs it renders, by RenderVar source name
    ("color", "depth"), which the Render Settings panel offers; empty lets any name be asked for."""

    id = ""
    name = ""
    namespaces: tuple[str, ...] = ()
    tiles = False
    aov_names: tuple[str, ...] = ()

    def setup_problem(self) -> str | None:
        """Why it can't render here, or None."""
        return None

    def settings_schema(self) -> list[dict[str, Any]]:
        """Its settings, as ``setting()`` makes them, for the Render Settings panel."""
        return []

    def start(self, task: Task) -> None:
        """Renders ``task`` (a ``Task``), reporting on it as it goes. Return at once."""
        raise NotImplementedError

    def cancel(self, task: Task) -> None:
        """Stops ``task``. Nothing it reports afterwards is used."""


class _Adapter:
    """What the app holds: forwards to the renderer with ``Task``s."""

    def __init__(self, renderer):
        self._renderer = renderer
        self._tasks = {}
        self.id = renderer.id
        self.name = renderer.name or renderer.id
        self.namespaces = tuple(renderer.namespaces)
        self.tiles = bool(renderer.tiles)

    def setup_problem(self):
        return self._renderer.setup_problem()

    def settings_schema(self):
        return list(self._renderer.settings_schema())

    def start(self, native):
        task = Task(native)
        self._tasks[id(native)] = task
        self._renderer.start(task)

    def cancel(self, native):
        task = self._tasks.pop(id(native), None)
        if task is not None:
            self._renderer.cancel(task)


def register_renderer(renderer: FinalRenderer) -> None:
    """Adds ``renderer`` (a ``FinalRenderer``) to the app's final renderers, replacing one with
    its id. Remove it in the plugin's ``deactivate()``."""
    if not isinstance(renderer, FinalRenderer):
        raise TypeError("register_renderer() needs a FinalRenderer, not %s" % type(renderer).__name__)
    return _app().register_final_renderer(_Adapter(renderer))


def unregister_renderer(id: str) -> None:
    """Removes the final renderer with ``id``."""
    _app().unregister_final_renderer(id)
