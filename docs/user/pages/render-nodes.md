# Render nodes: usdcc_node

`usdcc_node` is usdcc without a window. It runs on machines nobody sits at (render
farm machines, a spare workstation, a server) and renders usdcc's stages there. It ships
with usdcc, in the same folder, and uses the same renderers, plugins and settings.

!!! tip "Just want to set something up?"
    [Rendering on other machines: how to](render-network-howto.md) has step-by-step guides.
    This page explains how `usdcc_node` works and lists every option.

## What it does

`usdcc_node` has five commands. Each one is a different way to use a machine:

| Command | What it does | Runs until |
|---|---|---|
| `render` | Renders a stage's frames to files, like `husk` | The frames are written |
| `renderers` | Lists the renderers on this machine, and why one can't render here | It has listed them |
| `validate` | Checks a stage for problems | It has checked |
| `serve` | Joins render rooms and renders the frames artists send it | It is stopped |
| `queue` | Runs a render queue: it takes jobs from artists, keeps them, and hands their frames to nodes | It is stopped |

The first three are for scripts and farm managers such as Deadline, OpenCue, Tractor or
Flamenco: they run a command per frame or per chunk and read what it prints. The last two are
for usdcc's own way of rendering with other machines, described below.

## Where it is

| Package | `usdcc_node` |
|---|---|
| Windows installer | `%LOCALAPPDATA%\usdcc\current\bin\usdcc_node.exe` |
| Windows `.7z` | `<folder>\bin\usdcc_node.exe` |
| Linux `.tar.xz` | `<folder>/bin/usdcc_node` |
| macOS | `/Applications/usdcc.app/Contents/MacOS/usdcc_node` |

It is a console program: run it from a terminal, a script or a service. On macOS, open
usdcc once from Finder first, so that macOS lets the programs in it run.

For a farm, the `.7z` or `.tar.xz` unpacked into a folder named after its version works
best: every machine runs the same version, and nothing updates in the middle of a job.

```bash
usdcc_node --version
```

prints the version and what this build includes.

## How usdcc renders with other machines

Artists' usdcc instances and `usdcc_node` meet in **render rooms**. A render room is a
connection between usdcc programs, hosted by one of them, that the others join with an
**invite link**. Everything said in a room is encrypted.

There are two ways to use render rooms.

### Nodes help an artist directly

![The Swarm panel: Farm 01 renders a frame for Anna](images/swarm-node.png)

1. An artist hosts a render room in usdcc (**Render > Swarm > Host…**).
2. `usdcc_node serve` joins it with the room's link, on as many machines as you like.
3. The artist sets **Render on** to **Peers only** (or **This instance and peers**) and
   renders. usdcc sends the scene to the nodes, they render frames or tiles, and send the
   images back. The artist's usdcc writes the files.

The artist's usdcc is the queue here: if it closes, the job stops.

### A queue server keeps the jobs

![A queue server's web page with a finished job](images/queue-web-page.png)

1. `usdcc_node queue` hosts a render room and stays running, usually on a server.
2. `usdcc_node serve` joins it on each render machine.
3. Artists join the queue's room and set **Render on** to **Queue: <its name>**. usdcc
   sends the job to the queue, and the artist can close usdcc.
4. The queue hands the frames to the nodes and writes the files to a shared folder. It keeps
   its jobs across restarts, and has a web page that shows them.

### Which one?

| | Nodes help an artist | A queue server |
|---|---|---|
| Set up | Nothing to run but the nodes | A queue on a machine that stays on |
| The artist's usdcc | Must stay open until the job is done | May close once the job is sent |
| Several artists | Each one's jobs compete for the nodes | One queue, first come first served |
| Who the nodes trust | Each artist | The queue only |
| Where the frames go | The artist's folder | A shared folder, or fetched by the artist later |
| Watching | The Swarm and Render Queue panels | Those, and a web page for anyone |

## Trust and keys

A node renders only for programs it trusts, and a queue takes jobs only from artists it
accepts. Both go by **fingerprints**.

- **A fingerprint** names a program's key. Every usdcc profile and every `usdcc_node` has a
  key, made the first time it's needed. A fingerprint is 32 letters and digits; its first
  eight, written `abcd-efgh`, are enough everywhere usdcc asks for one.
- **Your fingerprint in usdcc:** open **View > Side Panels > Peers** and hold the mouse over
  **You: <your name>**. The tooltip says **Your key: abcd-efgh**.
- **A node's or a queue's fingerprint:** it prints it when it starts:

  ```text
  usdcc_node serve as "Farm 01", fingerprint euoa-hyqs (euoahyqsb7ssdts6qafxoivxhq2eyrp5)
  ```

- **Keep a node's key in a file** with `--key-file`. The node then has the same fingerprint
  every time it starts, whichever user runs it, and a machine image can carry it. The file is
  made when it doesn't exist, readable only by its owner. Treat it like a password.
- **A trust file** lists fingerprints, one or more a line; `#` starts a comment. A node reads
  it again when it changes, so you can add an artist without restarting the node:

  ```text
  # Lighting
  cjqt-4wq3   # Anna
  m2xp-9k4r   # Ben
  ```

A node that is asked by someone it doesn't trust declines. The frame goes back to the
artist's queue, for another machine.

## The commands

All commands take these options:

| Option | Does |
|---|---|
| `--profile <name>` | Which profile to use: its settings, logs and key. The default is `usdcc-node`, kept apart from the app's own |
| `--no-plugins` | Loads no plugins |
| `--plugin-path <folder>` | Also looks for plugins in the folders inside `<folder>`. Repeatable |
| `--no-gpu` | Starts without OpenGL, for a machine without a display. Storm can't render then |

What `usdcc_node` logs goes to the terminal's error output and to the profile's log folder.
Its normal output, what a script reads, goes to the standard output.

### render

Renders a stage's frames to files, then exits.

```bash
usdcc_node render shot.usda --frames 1-24 --renderer HdEmbreeRendererPlugin --output "renders/shot.####.exr"
```

| Option | Does | Default |
|---|---|---|
| `<stage>` | The USD file | |
| `--settings <path>` | The RenderSettings prim to use | The stage's own |
| `--frames <range>` | `12`, `1-24`, or `1-24x2` for every second frame | The settings' range |
| `--renderer <id>` | A renderer's id, as `usdcc_node renderers` lists them | The settings' renderer |
| `--camera <path>` | The camera prim | The settings' camera, else the stage's first camera |
| `--resolution <WxH>` | `1920x1080` | The settings' |
| `--output <pattern>` | Where the files go, relative to the current folder. `####` is the frame number | `renders/<stage>.####.exr` |
| `--format exr\|png` | OpenEXR (linear, AOVs as layers) or PNG | The settings' |
| `--tiles <XxY>` | Splits each frame into tiles, `2x2` | No tiles |
| `--time-limit <seconds>` | Stops a frame after this long; `0` waits until it's done | `0` |
| `--set <attribute=value>` | A renderer setting, as on the RenderSettings prim: `--set embree:ty:maxBounces=8`. Repeatable | |
| `--asset-env <name>` | The asset environment for resolving asset paths | `USDCC_ASSET_ENV`, else the configuration's |
| `--json` | Prints progress as JSON lines | |

- **What renders is the file on disk.** Options change the job only, never the file.
- **A stage without a RenderSettings prim** renders with the defaults of **Settings > Final
  Render**, through the stage's first camera.
- **No camera at all** is an error: there is no viewport to borrow one from.

It prints a line for each frame:

```text
table · Settings: 3 frame(s), 3 task(s) with Embree, to /shots/renders
task 1/3, frame 0001: running
task 1/3, frame 0001: done
wrote /shots/renders/table.0001.png
...
done: 3 file(s)
```

With `--json`, the same as JSON, one object a line, for a farm manager to read:

```json
{"event":"job","frames":1,"output":"/shots/renders","renderer":"HdEmbreeRendererPlugin","tasks":1,"title":"table · Settings"}
{"attempts":1,"event":"task","frame":1,"index":0,"status":"running"}
{"attempts":1,"event":"task","frame":1,"index":0,"status":"done"}
{"event":"file","path":"/shots/renders/table.0001.exr"}
{"event":"end","files":["/shots/renders/table.0001.exr"],"status":"done"}
```

!!! note
    Some renderers print statistics of their own on the standard output, Embree among them.
    Read only the lines that start with `{`.

**Exit codes:**

| Code | Means |
|---|---|
| `0` | Every frame was written |
| `1` | The job failed; the reason is on the error output |
| `2` | Bad arguments, or the stage, settings or renderer can't be used |
| `130` | Cancelled with ++ctrl+c++ |

### renderers

```bash
usdcc_node renderers
```

```text
HdStormRendererPlugin  Storm
HdEmbreeRendererPlugin  Embree
```

Lists every renderer this machine has, and why one can't render here (a missing licence, no
OpenGL). Run it on a new machine before you send it work. `--json` gives
`{"id", "name", "ready", "tiles"}` for each.

### validate

```bash
usdcc_node validate shot.usda --validation-profile Film
```

Checks a stage with a validation profile, as the app's Validation panel does, and prints what
it finds:

```text
0 errors, 0 warnings, 0 infos, 0 ignored in 17 prims (profile General)
```

| Option | Does |
|---|---|
| `--validation-profile <name or file>` | Which checks to run. The default is `General` |
| `--rules <folder>` | Also looks for rules and profiles in `<folder>`. Repeatable |
| `--fail-on error\|warning\|info\|never` | What makes it exit with `1`. The default is `error` |
| `--json` | Prints the findings as JSON lines |

Exit codes: `0` nothing found, `1` findings at or above `--fail-on`, `2` it couldn't run.
It needs no GPU. Use it in a publish step or in CI.

### serve

Joins render rooms and renders for the artists it trusts, until it is stopped.

```bash
usdcc_node serve --join "usdcc://join/10.0.0.5:47800#k=…&s=…" --trust-file trusted.txt --key-file node.key --name "Farm 07"
```

| Option | Does |
|---|---|
| `--join <link>` | A render room's invite link. Joined at start, and again 5 seconds after a lost connection. Repeatable |
| `--public` | Also joins every public render room on this machine and network, as they appear |
| `--trust <fingerprint>` | Renders for this fingerprint. Repeatable |
| `--trust-file <file>` | Renders for the fingerprints in this file, read again when it changes |
| `--key-file <file>` | The node's key, made there if it doesn't exist |
| `--name <name>` | The name artists see. The default is the machine's name |
| `--renderers <ids>` | Offers only these renderers, comma separated |
| `--inbox <folder>` | Where the scenes artists send are kept. The default is in the profile's folder |

- **It needs `--join` or `--public`**, and someone to trust. With nobody trusted it warns
  that it will decline every job.
- **It renders one frame or tile at a time**, from any room. For a machine with several GPUs,
  run one node per GPU, each with its own `--profile` and `--key-file`.
- **Scenes are kept by their contents** in the inbox, so a shot's textures arrive once, even
  over many jobs.
- **++ctrl+c++** stops it. It leaves its rooms first, and the artists' queues give its
  unfinished frames to other machines at once. A node that crashes is noticed after
  30 seconds.

When it runs, it prints:

```text
usdcc_node serve as "Farm 01", fingerprint euoa-hyqs (euoahyqsb7ssdts6qafxoivxhq2eyrp5)
joined Table renders
```

### queue

Runs a render queue server until it is stopped.

```bash
usdcc_node queue --host-room "Studio queue" --name "Studio queue" --port 47900 \
    --accept-file artists.txt --key-file queue.key \
    --state /srv/usdcc-queue --output-root /mnt/renders \
    --web 8080 --web-token-file web.token
```

| Option | Does |
|---|---|
| `--host-room <name>` | Hosts a render room of this name. Its invite link is printed |
| `--port <port>` | The hosted room's port. The default is the port of last time, or any free one the first time |
| `--local` | Hosts on this machine only (127.0.0.1), for trying it out |
| `--public` | Lets anyone on this network who finds the room in, without the link |
| `--join <link>` | Joins a room someone else hosts instead, such as one through a relay. Repeatable |
| `--name <name>` | The queue's name, which artists pick in **Render on**. The default is `Render queue` |
| `--accept <fingerprint>` | Takes jobs from this artist. Repeatable |
| `--accept-file <file>` | Takes jobs from the artists in this file |
| `--admin <fingerprint>` | May cancel, retry and remove anyone's jobs, not only their own. Repeatable |
| `--key-file <file>` | The queue's key, made there if it doesn't exist |
| `--state <folder>` | Where jobs, scenes and finished tiles are kept, to go on after a restart |
| `--output-root <folder>` | Where the frames are written, usually a shared folder |
| `--render` | Renders on this machine too, as well as on the nodes |
| `--web <port>` | Serves the queue's web page on this port; `0`: the port of last time, or any free one |
| `--web-token-file <file>` | The token for Cancel, Retry and Remove on the web page, made there if it doesn't exist |

Give `--host-room` or `--join`, one of them. When it runs, it prints:

```text
usdcc_node queue "Studio queue", fingerprint zext-xivu (zextxivuwgdbmn6zeeaoeskpi2wtpis6)
state in /srv/usdcc-queue; frames to /mnt/renders
link usdcc://join/10.0.0.5:47900#k=zextxivuwgdbmn6zeeaoeskpi2wtpis6&s=ez4Jn5d7QB9SJ2jNomNMsg
web http://10.0.0.5:8080/#s=TTDMy0TuDBMen_GAAuy8ow
queued table · default (q5bc15b6f55) from Anna
table · default done: 1 file(s)
```

- **The `link`** is what artists and nodes join. Nodes `--trust` the queue's fingerprint.
- **Artists not in `--accept`** have their jobs refused; their Render Queue says so.
- **The frames:** a job's output pattern is put under `--output-root`. A pattern that is
  absolute must already be inside it, or the job is refused. Without `--output-root` the
  frames stay in `--state` until the artist's usdcc is next in the room; it then fetches them
  into the folder the job named.
- **Restarts:** with the same `--state`, jobs carry on where they were. Running frames start
  again; finished frames stay finished. The `link` and `web` address stay the same too, as
  long as the queue keeps its `--key-file` and `--state`: nodes and artists get back in by
  themselves. The secrets in the links are kept in `links.json` in `--state`, readable only
  by the queue's user. Should the port be taken by something else meanwhile, the queue takes
  another one, and only the port in its link changes.
- **The web page** is at the `web` link, for anyone with the link, nothing installed. It
  shows the jobs, their frames and the nodes, live. Cancel, Retry and Remove need the token
  from `--web-token-file`, typed into the page once. The page uses plain `http://`: put an
  HTTPS reverse proxy in front of it on anything but a closed network.

## Machines without a screen

| Renderer | Needs | As a Windows service | Logged in, no monitor | Linux without a display |
|---|---|---|---|---|
| Embree, Arnold and other CPU renderers | Nothing | Yes | Yes | Yes, with `--no-gpu` |
| V-Ray | Its licence server | Yes | Yes | Not available |
| Storm | OpenGL 4.5 on the GPU | No | Usually | Not yet |

- **Storm is offered only where it works.** `usdcc_node` checks OpenGL when it starts;
  `usdcc_node renderers` says why Storm can't render when it can't.
- **For Storm on Windows**, let a user log on by itself and start the node at log-on with a
  scheduled task ([how to](render-network-howto.md#start-a-node-when-windows-starts)).
  A Windows service has no GPU for OpenGL.
- **A Windows service** (`usdcc_node service install`) isn't available yet.

## Settings

A node reads its settings from its profile's `usdcc.ini`, as the app reads its own: the
renderers' settings (**Settings > Renderers**) and the defaults of **Settings > Final
Render**. Set them up in usdcc, then copy the file into the node's profile, or pass
`--set` to `render`.

## When something goes wrong

| What you see | Why, and what to do |
|---|---|
| `Nobody is trusted (--trust, --trust-file): every job will be declined` | Give the node the artist's or the queue's fingerprint |
| The node joined, but the artist's job waits | The node declined it: check the fingerprint in its trust list. Or it lacks the job's renderer (`usdcc_node renderers`) |
| `serve: --join …: …` and exit code 2 | The link is wrong or the room isn't reachable. Copy the link again; check the host's firewall |
| `Storm can't render here: …` | The machine has no OpenGL 4.5 for it. Use another renderer, or a logged-on session with a GPU |
| `render: There is no renderer '…'` | Use an id from `usdcc_node renderers`, such as `HdEmbreeRendererPlugin` |
| `No camera: the render settings name none and the stage has none.` | Pass `--camera`, or add a camera to the stage |
| A queue refuses a job | The artist isn't in `--accept`, the job has no frames, or its output is outside `--output-root` |
| macOS says the program can't be opened | Open usdcc once from Finder, then **System Settings > Privacy & Security > Open Anyway** |

Other machines on another network can't reach a room hosted behind a router. For them, see
[the relay](relay.md).
