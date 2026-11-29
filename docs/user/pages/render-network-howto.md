# Rendering on other machines: how to

Step-by-step guides for [`usdcc_node`](render-nodes.md) and [the relay](relay.md). Each one
says what you need first and how to check that it works.

| I want to | Guide |
|---|---|
| Render from a script or a farm manager | [Render a shot from the command line](#render-a-shot-from-the-command-line) |
| Check a machine before sending it work | [Check a render machine](#check-a-render-machine) |
| Stop broken stages before they're published | [Check stages in a pipeline](#check-stages-in-a-pipeline) |
| Use other machines in the office while I work | [Use spare machines as render nodes](#use-spare-machines-as-render-nodes) |
| Send a job and close usdcc; let the team share the machines | [Set up a studio render queue](#set-up-a-studio-render-queue) |
| Connect people who work from home | [Run a relay](#run-a-relay) |
| Render on machines at another site, or mine at home | [Render with machines on another network](#render-with-machines-on-another-network) |
| Keep a node running on Windows, with Storm | [Start a node when Windows starts](#start-a-node-when-windows-starts) |

The examples use the sample scene, [table.usda](sample/table.usda), and write `usdcc_node`
for the program: use its full path from [where it is](render-nodes.md#where-it-is), or add
its folder to your `PATH`.

## Render a shot from the command line

You need: usdcc on the machine, and a stage saved to a file.

1. List the renderers to get the id of the one you want:

    ```bash
    usdcc_node renderers
    ```

2. Render frames 1 to 3 at 640 × 360 as PNG:

    ```bash
    usdcc_node render table.usda --renderer HdEmbreeRendererPlugin --frames 1-3 --resolution 640x360 --format png --output "renders/table.####.png"
    ```

3. It prints a line for each frame and ends with `done: 3 file(s)`. The files are in
   `renders/`, next to where you ran it.

![A frame rendered by usdcc_node](images/node-render.png){ width="480" }

**From a farm manager**, run one command per chunk of frames and read the exit code: `0`
means every frame was written, anything else means the chunk failed. Add `--json` to get
progress as JSON lines, and read only the lines that start with `{`:

```bash
usdcc_node render /shows/abc/shot_010.usda --frames 1001-1010 --output "/renders/shot_010/shot_010.####.exr" --json
```

Settings the stage doesn't have, or that should differ for this render, go on the command
line: `--camera /World/ShotCamera`, `--tiles 2x2`, `--time-limit 600`,
`--set embree:ty:maxBounces=8`. They change this render only, never the file.

## Check a render machine

You need: usdcc unpacked on the machine.

```bash
usdcc_node renderers
```

Each renderer that can render is listed with its id. One that can't says why, for example
`Storm` without OpenGL 4.5 or a renderer without its licence. For a farm's health checks,
`--json` gives `"ready": true` or `false` for each.

On a Linux machine without a display, add `--no-gpu`: CPU renderers work, Storm doesn't.

## Check stages in a pipeline

You need: usdcc on the machine that runs the check. No GPU.

```bash
usdcc_node validate shot.usda --validation-profile General --fail-on warning
```

It prints each finding, then a summary:

```text
error: /World/ElementCount.primvars:dirt: dirt: vertex needs 6 values (6 points), and it has 8, which fits faceVarying (face corners) [usdccValidators:Primvars]
...
```

It exits with `1` when it finds anything at or above `--fail-on`, so a publish step or a CI
job can stop there. `--json` gives the findings as JSON lines.

## Use spare machines as render nodes

You need: your usdcc, and usdcc on each machine that will render, all on one network.
Your usdcc stays open until the job is done. (To close it, [set up a queue](#set-up-a-studio-render-queue)
instead.)

**In your usdcc:**

1. Choose **Render > Swarm**, then **Host…**.
2. Name the room, for example `Table renders`, leave **Who can join** as it is, and click
   **Host**. The room's invite link is now on your clipboard. Save it in a text file for the
   next steps.
3. Find your fingerprint: **View > Side Panels > Peers**, and hold the mouse over
   **You: <your name>**. Note the **Your key** value, such as `cjqt-4wq3`.

**On each render machine:**

4. Start a node with the link and your fingerprint:

    ```bash
    usdcc_node serve --join "usdcc://join/10.0.0.5:47800#k=…&s=…" --trust cjqt-4wq3 --name "Farm 01" --key-file node.key
    ```

5. It prints `joined Table renders`. The machine now shows in your Swarm panel, with
   **Takes jobs: Yes**.

!!! note "Windows asks about the firewall"
    The first time usdcc hosts a room, Windows asks whether to let it through the firewall.
    Allow it on private networks, or the nodes can't connect.

**Back in your usdcc:**

6. Open **Render > Render Settings**. At the bottom, set **Render on** to **Peers only**
   (or **This instance and peers** to render on your machine too).
7. Choose **Render > Render Frame** or **Render Animation**.

The Swarm panel shows each node working; the Render Queue's **Worker** column says who
rendered each frame. The files are written by your usdcc, to its usual output folder.

![The Swarm panel while Farm 01 renders](images/swarm-node.png)

![The Render Queue after the frame came back](images/render-queue-peers.png)

**For a team without a fixed host:** host the room with **Who can join: Anyone on this
network (a public room)**, and start the nodes with `--public` instead of `--join`. They join
every public render room they find, and wait for the next one when it closes. Trust still
applies: list the team's fingerprints in a trust file with `--trust-file`.

## Set up a studio render queue

You need: a machine that stays on for the queue (it needs no GPU), the render machines, and
a folder everyone can open, such as `/mnt/renders` or `\\server\renders`. The artists'
usdcc and every node must reach the queue's machine on two ports; this guide uses 47900 for
the room and 8080 for the web page.

**1. Collect the artists' fingerprints.** Each artist opens **View > Side Panels > Peers**,
holds the mouse over **You: <name>** and sends you the **Your key** value. Put them in
`artists.txt`, one a line:

```text
cjqt-4wq3   # Anna
m2xp-9k4r   # Ben
```

**2. Start the queue** on its machine:

```bash
usdcc_node queue --host-room "Studio queue" --name "Studio queue" --port 47900 --accept-file artists.txt --key-file queue.key --state /srv/usdcc-queue --output-root /mnt/renders --web 8080 --web-token-file web.token
```

It prints its fingerprint, its `link` and its `web` address. Keep all three: they stay the
same each time the queue starts.

**3. Start a node on each render machine**, trusting the queue only:

```bash
usdcc_node serve --join "usdcc://join/10.0.0.5:47900#k=…&s=…" --trust zext-xivu --name "Farm 01" --key-file node.key
```

**4. Each artist joins the queue** in usdcc: **Render > Swarm > Join…**, paste the queue's
link, **Join**. To be in it every time usdcc starts, add the link to **Settings > Peers >
Rooms joined at start**.

**5. Each artist sends jobs to it:** in **Render > Render Settings**, set **Render on** to
**Queue: Studio queue**, then **Render Frame** or **Render Animation**. usdcc says
*You may close the app*: the job is the queue's now.

![Render on: Queue](images/render-settings-queue.png)

The artist's Render Queue lists the job under **On Studio queue**. The frames appear under
`/mnt/renders`, in a folder per job.

![The artist's Render Queue: a job on the queue](images/render-queue-server.png)

**6. Watch it in a browser.** Send the `web` address to whoever needs it: producers,
supervisors, the farm's admin. Nothing to install. To cancel, retry or remove jobs from the
page, type the contents of `web.token` into **Token** at its top right.

![The queue's web page](images/queue-web-page.png)

**Good to know:**

- Restart the queue with the same `--state` and `--key-file`, and it carries on with its
  jobs, with the same link and web address. The nodes and the artists' usdcc get back in by
  themselves; nobody needs a new link. Keep `queue.key` and the `--state` folder private:
  between them they hold the queue's key and its links' secrets.
- Without `--output-root`, the queue keeps the frames, and each artist's usdcc fetches its
  own the next time it is in the room.
- Artists can cancel, retry and remove their own jobs from the Render Queue panel. Give a
  supervisor `--admin <fingerprint>` to manage everyone's.
- For a small team with one big machine, add `--render` to the queue: it renders too.

## Run a relay

You need: a server both sides can reach from the internet, such as a small cloud machine,
with Python 3.10 or later, one open port, and ideally a domain name for `wss://`.

1. Copy `tools/usdcc_peers` from usdcc's folder to the server, and install it:

    ```bash
    pip install ./usdcc_peers
    ```

2. Make a token, so strangers can't host rooms on your relay:

    ```bash
    openssl rand -hex 16 > relay.token
    ```

3. Start it:

    ```bash
    usdcc-relay --port 8443 --token-file relay.token
    ```

    It logs `Relaying on 0.0.0.0 port 8443`.

4. For `wss://`, put an HTTPS reverse proxy in front of it, or give it a certificate with
   `--certfile` and `--keyfile` ([details](relay.md#ws-or-wss)).

5. Check it from your own machine:

    ```bash
    curl https://relay.studio.example/health
    ```

    The answer is `ok`.

6. Keep it running: as a service of your server's system, or in Docker with the package's
   `Dockerfile` ([details](relay.md#with-docker)).

Give the relay's address and the token to whoever will host rooms through it. Nobody else
needs either.

## Render with machines on another network

For example: you work from home and the render machines are in the office, or a freelancer
renders on their own machines for you. Both sides are behind routers.

You need: [a relay](#run-a-relay) both sides reach, its address and its token.

**In your usdcc:**

1. **Edit > Settings... > Peers > Rooms:** set **Relay** to the relay's address, such as
   `wss://relay.studio.example`, and **Relay token** to its token.

    ![Settings > Peers: the relay](images/relay-settings.png)

2. **Render > Swarm > Host…**, name the room, and tick **Through the relay, for people on
   other networks**. Click **Host**.

    ![Host through the relay](images/relay-host-dialog.png){ width="460" }

3. After a moment the link is on your clipboard. It starts with `usdcc://join?relay=`.
   Send it to whoever runs the render machines, together with your fingerprint (hold the
   mouse over **You:** in the Peers panel).

**On each render machine:**

4. Start a node with that link:

    ```bash
    usdcc_node serve --join "usdcc://join?relay=wss://relay.studio.example/r/qn354jfbyn#k=…&s=…" --trust cjqt-4wq3 --name "Farm 01" --key-file node.key
    ```

    It needs no relay settings: the link says where the relay is.

**Back in your usdcc:**

5. The node shows in the Swarm panel. Set **Render on** to **Peers only** in Render
   Settings, and render, as in [Use spare machines as render nodes](#use-spare-machines-as-render-nodes).

The scene and every rendered image go through the relay, encrypted. Large frames take as
long as the slower of the two internet connections allows.

**A colleague at home, instead of a node:** they choose **Render > Swarm > Join…**, paste
the link, and tick **Takes jobs** on the room's row in their Swarm panel. Their usdcc then
renders for you while they keep it open.

## Start a node when Windows starts

Storm needs the GPU, which a Windows service doesn't get. Run the node in the session of a
user who logs on by itself instead.

You need: a Windows user for rendering, set to log on automatically, and the node's files in
a folder such as `C:\farm`.

1. Log on as that user and open a Command Prompt.
2. Create a task that starts the node at log-on:

    ```bash
    schtasks /Create /TN "usdcc render node" /SC ONLOGON /RL LIMITED /TR "\"C:\Program Files\usdcc\bin\usdcc_node.exe\" serve --public --trust-file C:\farm\trusted.txt --key-file C:\farm\node.key"
    ```

    Use the path to `usdcc_node.exe` of your installation, and `--join` with a link instead
    of `--public` if the room isn't public.

3. Log off and on again. Check in Task Manager that `usdcc_node.exe` runs, and that
   `usdcc_node renderers`, run in that session, lists Storm without a problem.

The node reads `trusted.txt` again whenever it changes: add an artist's fingerprint there
and they can render on it, with no restart.
