# Stage Web Viewer (plan)

A web link for a stage. Whoever opens it sees the stage in 3D in a browser, with a camera of their
own and nothing to install, and sees it change as the peers of a shared stage
([SHARED_STAGE.md](SHARED_STAGE.md)) edit it. `usdcc_node` ([RENDER_NODE.md](RENDER_NODE.md))
serves it: it holds the stage, turns it into glTF, and tells the pages what changed.

**Status:** planned 2026-11-29. Nothing is built. Two spikes ran the same day on macOS (§4):
exporting with the glTF plugin usdcc ships, and exporting materials alone with it. "Checked" below
means read in this repository or in the plugin's source, "measured" means a spike tried it;
everything else is an assumption until it's tried.

## 1. Decisions

- **The scene, not pixels.** The page gets geometry and materials and draws them itself. That is
  what [VIEWPORT_BROADCAST.md](VIEWPORT_BROADCAST.md) decided against for a broadcast, and the
  reasons still hold there; §2 says when each one fits.
- **A mode of `usdcc_node`,** `usdcc_node view`, as the queue server is (RENDER_NODE.md §1). The
  page stays up when the artists' instances close, and the work of exporting isn't done on an
  artist's machine. The same classes can serve it from the app later (§12).
- **For a shared stage, the node is a member that only watches.** It opens the stage as any member
  does and gets the live layer's edits through `StageSync`. No new protocol for the stage's side.
- **The page is a guest in a room of the node's own,** as the queue's page is (RENDER_NODE.md
  §4.5). A guest never gets `stage/<id>` ([PEERS.md](PEERS.md) §6.1); the node is the bridge.
- **glTF 2.0, with one node per prim.** A scene file of JSON that names its buffers by URL, and
  buffer files named by the hash of their content. A change sends a new scene file and only the
  buffers that are new; the browser's cache has the rest.
- **Our own writer for nodes and geometry.** The plugin usdcc ships loses the prims' identity (§4),
  and without it a page can't be told which object moved.
- **The shipped plugin for materials.** It already maps USD's materials to glTF's, with the
  extensions and the texture packing (§7). Exporting materials alone with it works (§4).
- **The page shows what the Storm viewport shows.** The universal `outputs:surface`, a
  UsdPreviewSurface as a rule, is what's translated. No renderer's own network is (§7).
- **three.js, vendored.** Not `<model-viewer>`: it doesn't let a page move one node. Nothing from a
  CDN, as for every page usdcc serves (RENDER_NODE.md §4.5).
- **Watching only,** in the first version. A page sends nothing that changes the stage.
- **glTF 2.1's references between files aren't used yet.** Khronos announced them on 2026-06-11
  ("External Assets"); no loader is known to read them, and they can't override anything inside a
  referenced file. §6's layout is made to move to them later.

## 2. Beside Viewport Broadcast

| | Viewport Broadcast | Stage Web Viewer |
|---|---|---|
| What is sent | Pictures of the host's viewport | Geometry, materials and textures |
| The camera | The host's; one watcher may navigate | Each viewer's own |
| The renderer | Any, the host's | three.js in the browser |
| Cost per viewer | The host's GPU and upload | A download, then the viewer's own GPU |
| A large stage | Works at any size | Up to what a browser loads (§10.3) |
| Materials | Exact | glTF's PBR, as close as the preview surface is |
| Assets leave the machine | No | **Yes** |
| Needs a usdcc instance open | Yes, the host's | No: the node |

A broadcast is for showing a picture: a lighting review, a client. The web viewer is for looking
around a model or a layout while it's being worked on.

## 3. What's already there

*Checked* in this repository:

| Part | Where | Use here |
|---|---|---|
| A room that serves a page and a WebSocket on one port, with guests | `usdcc_peers`: `Room`, `PageServer` (`page_server.cpp`) | The page's room. `PageServer` needs four changes (§10.1) |
| A page of the node's, in its own guests-only room | `QueueWeb` (`src/cpp/node/queue_web.h`), `src/cpp/node/web/` | The pattern: `HostOptions::guests`, `pageDirectory`, a channel open to guests with a snapshot provider |
| The theme's tokens as CSS | `usdcc.css`, copied beside the page | The page's look |
| One live layer kept equal, knowing nothing of rooms | `StageSync` (`share/stage_sync.h`) | The node's stage follows the peers' edits |
| Sharing, opening, files for a member who hasn't them | `SharedStages` (`share/shared_stages.h`) | The node opens a shared stage. It takes the app's `PeersController`, `StageManager` and `UndoManager`, and asks questions through `Hooks` (§5.1) |
| Peers' selections, cameras and frames | `stage/<id>/presence`, `PresenceHub` | Shown in the page (phase 5) |
| A drag's values while it moves | `stage/<id>/drag` | The page sees a prim move during a drag |
| The glTF file format plugin, reading and writing | `usdGltf` in the `adobe-fileformats` pack ([USD_PLUGINS.md](USD_PLUGINS.md)), Apache-2.0 | Materials (§7) |
| MaterialX translation graphs and a baker | `libraries/bxdf/translation/` and `usdBakeMaterialX` in the OpenUSD build | Later (§7.3). *Not run* |

Not there: any glTF writing of usdcc's own, three.js, a page server that serves generated files.

## 4. What the spikes found

2026-11-29, macOS arm64, OpenUSD 26.08 with the pack's `usdGltf`, driven by
`usdcat --flatten <stage> -o <file>.glb`: flattening and then exporting, as the node would.

**Speed and size.** The times include starting the process and opening the stage.

| Scene | Flatten to USDC | Flatten to GLB | GLB |
|---|---|---|---|
| One mesh, a million points, 998,001 quads | 0.17 s | 0.21 s | 48 MB, from a 12 MB USDC |
| 5,000 meshes of 8 points, each with a transform | 0.29 s | 0.35 s | 6.1 MB |

Exporting is fast enough to do on every change. The size is the limit: the GLB isn't compressed,
so a change to anything would send 48 MB again. That is what §6's separate buffers are for.

**What the plugin's exporter does to a stage:**

1. **Mesh prims lose their names.** One with a transform becomes a node named `MeshTransform`;
   `/World/Big` got no name at all.
2. **A mesh without a transform is merged into its parent's node.** `/World/B` with five visible
   meshes below it came out as one node with one mesh of five parts.
3. **The default prim is replaced** by a node `correctionNode` that holds the units' scale.
4. **Cube, Sphere and the other implicit shapes get a node and no geometry.**
5. **Time samples are dropped.** No animation comes out.
6. **Guide purpose is exported.** Invisible and inactive prims are left out, correctly.
7. **A mesh of one quad got normals of zero,** and every mesh logs "Invalid mesh topology" for its
   last face. The million points' normals were right, and authored normals pass through.
8. **What works:** instanceable references and a point instancer's instances share one mesh, a
   UsdPreviewSurface's constants, display colors, cameras, sphere and distant lights. Dome lights
   and curves are skipped with a warning.

Points 1 to 3 rule it out for a page that is told what changed by prim path. Its source keeps each
node's path while reading (`Node::path` in `usdData.h`), so a patch could carry it through; points
2, 4, 6 and 7 would still need fixing there, and §6's separate buffers would still be ours to
write.

**Materials alone.** A stage with three materials and no mesh, exported to `.gltf`, 0.18 s:

- Both materials with a universal surface came out, though nothing was bound to them.
- Separate roughness and metallic textures were packed into one image, as glTF wants.
- Clearcoat came out as `KHR_materials_clearcoat`.
- A material with a UsdPreviewSurface and an `outputs:moonray:surface` gave the preview surface.
- A material with only `outputs:moonray:surface` was skipped with a warning. The list is then
  shorter than the stage's: materials are matched by name, not by position.
- The images are inside the `.bin`, not files of their own.

**Not tried:** loading any of it in three.js; splicing the plugin's materials into a scene of
ours; flattening a real shared stage with many layers, which will cost more than these files did.

## 5. The parts

```
 artists' usdcc ──┐
 artists' usdcc ──┼── room, stage/<id> ──► usdcc_node view ──► room for guests ──► browsers
 (host)         ──┘    edits, drags,        │  the stage, kept     page, scene.gltf,
                       presence             │  equal by StageSync  buffers, patches
                                            └─ or a stage file, with no room at all
```

### 5.1 The stage

Two sources, one pipeline after them:

- **A file:** `usdcc_node view shot.usda`. The stage opens from disk and is reloaded when one of
  its layers changes there. No room, no peers. It is the first thing built, and what the tests use.
- **A shared stage:** `usdcc_node view --join <link>`. The node joins the room, opens the stage
  shared in it and never edits it.
  - **Its files:** the same paths, `--root <folder>` where the host's root is on this machine, or
    `--fetch-files` to get them from the host (SHARED_STAGE.md §3, phase C).
  - **Nobody answers questions** (RENDER_NODE.md §1): `SharedStages`' `ask` hook answers from
    those arguments. Files that differ from the host's and no `--fetch-files` is an error, logged,
    and the node waits for the stage to be shared again.
  - **`SharedStages` wants the app's `PeersController`, `StageManager` and `UndoManager`.**
    Whether the node can make them as they are, or the member's side must be split out of
    `SharedStages`, is phase 3's first question. *Not checked.*
  - **The node says what it is,** in the per-peer state `org.usdcc.stage/web-viewer`: `{name, link}`. The
    Peers panel shows it beside the shared stage, so everyone in the room knows the stage is on a
    web page, and the host can remove the node as any member.

### 5.2 The exporter

`WebScene`, without widgets or rooms: a stage in, a scene out, and after each change of the stage
what is new. §6 and §8.

### 5.3 The room and the page

`StageWeb`, as `QueueWeb`: hosts the guests' room, serves the page and the scene's files, sends
`WebScene`'s changes. §8 to §10.

## 6. The scene as glTF

### 6.1 The files

| File | Holds | Changes |
|---|---|---|
| `scene-<rev>.gltf` | Nodes, meshes' accessors, materials, cameras, lights. JSON, a kilobyte or so per mesh | A new one per revision that needs it (§8) |
| `g-<hash>.bin` | A buffer: one large mesh, or many small ones | Never. New content is a new file |
| `t-<hash>.png`, `.jpg` | A texture | Never |

- **A buffer per large mesh.** A mesh of 256 KB or more has a file to itself.
- **Small meshes share buffers,** up to 4 MB each, in the stage's order: 5,000 small meshes are two
  files, not 5,000 requests. A small mesh that changes is written to a new file of its own; the
  shared files are packed again only when the scene is built from nothing.
- **A mesh's own hash** is in its `extras`, apart from the file's name, so the page can tell a mesh
  it already has wherever its bytes are (§9).
- **Kept** under the profile's data folder, `web/<id>/`. Files no revision of the last ten minutes
  names are removed.

### 6.2 Nodes

- **One node per prim** that is drawn or has a transform: Xform, Scope, Mesh, the implicit shapes,
  Camera, the lights, and instance proxies. A mesh is on its own prim's node, never its parent's.
- **`extras.path` is the prim's path.** That is the identity everything else uses. `name` is the
  prim's name, for other viewers; three.js changes names to make them unique, so the page reads
  `extras` (which it finds in `userData`).
- **The matrix** is the prim's local transformation at the stage's time (§17 #6).
  `resetXformStack` is folded in: the parent's world matrix inverted, then the prim's.
- **Up axis and units** are a root node, as the plugin does it: a Z-up stage is rotated, and the
  scale is `metersPerUnit`, since glTF is in metres and Y-up.

### 6.3 What is exported

| USD | glTF | Notes |
|---|---|---|
| Mesh | A mesh, triangulated with `HdMeshUtil` | Left-handed orientation respected. 32-bit indices, float positions |
| Normals | Authored ones. None on a polygonal mesh: none written, and the viewer shades it flat, as Storm does. A subdivision mesh: smooth, computed | The cage, not the limit surface, at first |
| Face-varying `st` and normals | Vertices split where the values differ | |
| `primvars:st` | `TEXCOORD_0`, v flipped | The name the material's reader asks for, later |
| `displayColor`, `displayOpacity` | A color per vertex, or the base color of a material made for it | Only where no material is bound |
| GeomSubsets with materials | A primitive per subset | |
| `doubleSided` | The material's `doubleSided` | A material is written twice when both are needed |
| Cube, Sphere, Cylinder, Cone, Capsule, Plane | A mesh from OpenUSD's `GeomUtil` generators | |
| Instanceable prims | A node per instance proxy; the prototype's mesh is made once | The hash makes equal meshes one |
| PointInstancer | `EXT_mesh_gpu_instancing` | three.js reads it. Until phase 4: the first 10,000 instances as nodes |
| Camera | A camera | The page lists them |
| Distant, sphere and spot lights | `KHR_lights_punctual` | Off in the page by default (§9) |
| Rect, disk, cylinder and dome lights | Nothing | The page has its own light |
| Curves, points, volumes | Nothing, at first | Listed in the page as not shown |
| Skeletons | The mesh's points as authored | Not posed. Later |
| Time samples | The value at the stage's time | Animation later (phase 6) |

- **Purposes:** default and proxy, as the viewport's defaults are
  ([VIEWPORT_DISPLAY.md](VIEWPORT_DISPLAY.md) §3.1). Render and guide are left out. A stage with
  proxies is then as light in the browser as it is in the viewport.
- **Invisible prims** have a node, hidden, and no mesh until they're shown.
- **Inactive prims and unloaded payloads** aren't in the scene. The node loads every payload, as a
  member does.
- **A mesh over the limit** (§10.3) is a box of its extent, and the page says so.

## 7. Materials

### 7.1 Which network

The surface a material has for the **universal render context**: `outputs:surface`. It is what
Storm draws, what every renderer without nodes of its own falls back to, and what a material made
in the Material Editor keeps beside a renderer's network ([MOONRAY.md](MOONRAY.md) §7.7). So a
MoonRay, Arnold or V-Ray material shows as its preview surface, with no translator.

The plugin prefers `outputs:mtlx:surface` when it is an OpenPBR surface, which carries more:
transmission, coat, sheen, subsurface.

### 7.2 Through the plugin

*Checked* in its source (`layerReadMaterial.cpp`, `gltfExport.cpp`):

- **It reads** UsdPreviewSurface, OpenPBR through MaterialX, and Adobe's Standard Material. Per
  input: a constant, or a straight chain of texture coordinates, an optional 2D transform, an
  image, and an optional scale and bias.
- **It writes** glTF's metallic-roughness material with about twenty extensions (clearcoat,
  transmission, volume, sheen, IOR, specular, emissive strength, texture transform, unlit...),
  and packs occlusion, roughness and metallic into one image. three.js reads the common ones;
  an extension it doesn't know is ignored.
- **It doesn't read** `standard_surface`, procedural networks, or any renderer's own shaders.

How the node uses it, through USD's own export call and nothing private:

1. Copy the stage's Material prims, flattened, into a layer of their own, renamed `m0`, `m1`, ...
   so the names are unique and the result is matched by name.
2. Export that layer to a `.gltf` in a temporary folder.
3. Take `materials`, `textures`, `samplers` and `images` from the result into the scene, with
   their indices shifted. Each image is cut out of the result's `.bin` into `t-<hash>.<ext>`.
4. Do it again only when something under a Material prim changes.

- **Without the pack,** or with `--no-materials`: display colors and a neutral grey.
- **A material the plugin skips** (no universal surface) gets the same grey, and is in the page's
  list of approximated materials.
- **Textures** larger than `--max-texture` (2048) are scaled down. UDIM sets and formats a browser
  can't show (EXR, TX) are *not looked at yet*: until they are, such an input is its constant.

### 7.3 Materials without a preview surface

In order, none of it in the first phases:

1. **Grey, and listed.** §7.2.
2. **Make Preview Surface,** an action in the Material Editor ([MATERIAL_EDITOR.md](MATERIAL_EDITOR.md))
   that writes a UsdPreviewSurface beside a renderer's network. The translation belongs there and
   not in the exporter: Storm, the page and every other program gain from it, and the artist can
   correct the result. Per renderer it is a table for its main surface shader: `DwaBaseMaterial`'s
   albedo, metallic, roughness, emission, normal and opacity, with the image maps connected
   straight to them. Arnold's `standard_surface` has MaterialX's parameters.
3. **MaterialX:** `standard_surface_to_gltf_pbr.mtlx` and the baker, for `standard_surface` and
   procedural graphs. The baker draws with OpenGL or Metal, so it has Storm's limits on a machine
   without a screen (RENDER_NODE.md §5).

Layered materials, hair, skin and procedural patterns stay approximations. A converter from any
network to PBR isn't planned (§16).

## 8. Keeping it live

### 8.1 What changed

`WebScene` listens to the stage's `UsdNotice::ObjectsChanged`. `StageSync` applies a peer's batch
in one change block, so a batch is one notice. Changes are gathered for 100 ms, then sorted:

| Change | Becomes |
|---|---|
| A transform op or `xformOpOrder` | A patch: the node's matrix |
| `visibility` | A patch: the node's flag. Shown for the first time: a revision, since its mesh is new |
| Points, topology, normals, a primvar | That mesh again: a new buffer if its hash is new, and a revision |
| `material:binding`, anything under a Material prim | The materials again (§7.2), and a revision |
| A prim added, removed, activated, renamed, a reference or variant changed (a resync) | That subtree again, and a revision |
| `purpose`, `doubleSided`, a camera's or light's attributes | That node again, and a revision |
| Anything else (metadata, custom attributes, session-only UI data) | Nothing |

- **A patch** changes nothing but numbers the page already has objects for. It needs no file.
- **A revision** is a new `scene-<rev>.gltf`. The page loads it; the buffers it had come from the
  browser's cache, and from phase 4 on the meshes it had aren't even parsed again (§9).
- **The whole stage is never flattened.** The exporter reads composed values prim by prim, and a
  resync re-reads its subtree only.
- **Revisions are at most two a second.** Patches aren't held back.

### 8.2 Channels

In the guests' room, both open to guests:

| Channel | Delivery | Messages to the page |
|---|---|---|
| `org.usdcc.stage/web` | Ordered | `snapshot {name, rev, scene, files, accent, notes}` on joining; `scene {rev, scene, notes}`; `patch {rev, nodes: {<path>: {matrix?, visible?}}}`; `closed {reason}` |
| `org.usdcc.stage/web/live` | Latest only | `live {rev, nodes: {<path>: {matrix}}}`: every node a drag has moved since `rev`, so a dropped one loses nothing. From phase 5, `presence {peers}` |

- **`rev`** counts the ordered messages. A `live` for a revision the page isn't at yet waits.
- **A drag:** `StageSync` applies a peer's previews to the node's live layer, 20 a second. Those
  come out as `live`; the batch at the drag's end is the `patch`.
- **Joining late:** the snapshot provider writes the current revision's scene file if no page has
  asked for it yet, and names it. Scene files are written only when a page needs one.
- **`notes`** is what the page tells the viewer: approximated materials, prims left out, meshes
  over the limit.
- **From the page:** nothing, in the first version.
- **Nobody watching:** changes are gathered but nothing is exported until a page joins.

## 9. The page

`src/cpp/node/web/stage/`: plain HTML, CSS and JavaScript with `usdcc.css`, no framework and no
build step, as the queue's page.

- **three.js** (MIT), a fixed version, copied into the repository with its licence
  ([RELEASE.md](RELEASE.md) §6): the module, `GLTFLoader`, `OrbitControls`, `RoomEnvironment`.
  `GLTFLoader` imports from `../utils/`, so the files keep their folders (§10.1).
- **The view:** orbit, pan and zoom with the mouse and with touch; Frame All, and Frame Selected.
  The first load frames the scene; later revisions leave the camera alone.
- **Light:** three.js's built-in room environment, which needs no file. A switch for the scene's
  own lights.
- **Patches** go to objects by a map from prim path to object, kept from each load.
- **A revision** loads beside the old scene and replaces it when it's ready, so nothing flickers.
- **Meshes it already has** are reused by their hash. *To check in phase 0:* `GLTFLoader` passes
  `loadMesh` to its plugins, which could hand back a mesh the page kept. If it doesn't, the page
  reads our scene files itself for geometry (we write them, so the reader is small) and uses
  `GLTFLoader` for materials only.
- **Clicking an object** shows its prim path, type and material. A collapsible outliner from the
  nodes. Both come free with a node per prim.
- **The scene's cameras** in a list: look through one.
- **Notes:** what §8.2's `notes` says, behind a small badge.
- **Down to a phone's width,** dark only, the app's tokens and accent, as RENDER_NODE.md §4.5.
- **Phase 5:** each peer's selection as a box in its color, each peer's camera as a frustum, and
  Follow.

## 10. Serving and access

### 10.1 The page server

`PageServer` serves a page folder's files by plain name, whole, with `Cache-Control: no-store`
and one request per connection. *Checked.* It needs:

1. **Folders below the page folder,** each part a plain name, for three.js's modules.
2. **A second folder for generated files,** at `/f/<token>/<file>` (§10.2), with
   `Cache-Control: private, max-age=31536000, immutable` for the hashed names.
3. **Large files sent in pieces,** not read whole into one write.
4. **The types** `.gltf` (`model/gltf+json`), `.bin`, `.jpg`, `.webp`.

More than one request per connection would help a scene of many files. Not at first: §6.1's
shared buffers keep the count low.

### 10.2 Who sees the scene

- **The link is a guest's,** `http://<node>:<port>/#s=<secret>`. The node prints it.
- **The page itself is served to anyone** who reaches the port, as every guests' page is: the
  secret is in the link's `#`, which no request carries. The scene must not be.
- **The scene's files are under a token:** 32 random hex characters, new at each start, that only
  the `snapshot` names, and the snapshot is sent only after the secret. Without the token every
  file is a 404.
- **On a plain `http://` link nothing is encrypted** (PEERS.md §16 question 11). Behind an HTTPS
  reverse proxy for anything but a closed network.
- **Whoever has the link has the geometry and the textures.** That is the feature, and the reason
  the node announces itself in the room (§5.1).

### 10.3 Limits

| Limit | Default | Over it |
|---|---|---|
| `--max-mesh` | 64 MB | The mesh is a box of its extent |
| `--max-scene` | 1 GB of buffers and textures | The largest meshes become boxes until it fits |
| `--max-texture` | 2048 pixels | Scaled down |
| Guests | The room's limit | Refused |

No compression at first. Later, in this order: positions and normals quantized
(`KHR_mesh_quantization`, half the size, nothing to decode), then meshopt
(`EXT_meshopt_compression`), which three.js reads with a small decoder.

## 11. Running it

```
usdcc_node view shot.usda --web 8080
usdcc_node view --join "usdcc://join/...#k=...&s=..." [--stage <name or id>] --web 8080
                [--root D:/projects] [--fetch-files] [--key-file view.key] [--name "Review page"]
                [--local] [--no-materials] [--max-mesh 64MB] [--max-scene 1GB] [--max-texture 2048]
```

- **`--stage`** picks one when the room shares several. Without it: the first shared, and the
  next one when that ends.
- **`--local`** serves on 127.0.0.1 only, as the queue's.
- **`--no-gpu`** works: nothing here draws.
- **Ctrl+C** sends `closed` to the pages and leaves the room.
- **The stage ends** (the host stops sharing or leaves): the pages keep the last scene and say
  the stage is no longer shared. The node waits for the next.
- **Profile, key file, joining again after a lost room:** as `serve` (RENDER_NODE.md §4.2).

## 12. In the app (later)

`WebScene` and `StageWeb` have no need of the node. The Peers panel's section for a shared stage
gets **Web Link** for the host: the app hosts the page's room itself, for a team with no node
running. The exporting is then on the host's machine, and the page ends with the instance.

## 13. The code

| Part | Where | Links |
|---|---|---|
| `WebScene`, the glTF writer | `usdcc/usd/web/web_scene.h`, in `usdcc_usd` | USD, Qt Core. `HdMeshUtil` and `GeomUtil` from OpenUSD |
| Materials through the plugin | `usdcc/usd/web/web_materials.h`, in `usdcc_usd` | `SdfLayer::Export`; no header of the plugin's |
| `StageWeb` | `usdcc/usd/share/stage_web.h`, in `usdcc_usd_ui`, beside `SharedStages` | `usdcc_peers`. The node loads `usdcc_usd_ui` already (RENDER_NODE.md §3.2) |
| `PageServer`'s changes | `usdcc_peers` | `HostOptions::filesDirectory`, `Room::filesToken()` |
| The `view` command | `src/cpp/node/view_command.cpp` | |
| The page, three.js | `src/cpp/node/web/stage/`, copied to `node-web/stage/` | |

The scene file is written with Qt's JSON, the buffers by hand: no glTF library is needed to write
one.

## 14. Phases

| Phase | Builds | Done when |
|---|---|---|
| **0. Spikes** (two done, §4) | A page that loads a hand-made `scene.gltf` with two buffers in three.js; the plugin's materials spliced into it; `loadMesh` in a plugin (§9) | The page shows it with its textures; a second revision reuses a mesh without fetching or parsing it, or we know it must be read by our own code |
| **1. A file** | `WebScene` for meshes, implicit shapes, transforms, display colors, instances, cameras; the files of §6.1; `PageServer`'s changes; `StageWeb` with `snapshot`; the page with orbit and Frame; `usdcc_node view <file>` | A browser on the link shows `test_data/cube_and_sphere.usda` and a stage of 5,000 meshes; a file without the token is a 404; the million-point mesh loads |
| **2. Live** | The notices sorted (§8.1), `patch`, `scene`, reloading a changed file | Editing the file's transform moves the object in the page without a reload; adding a prim shows it; one changed mesh fetches one new buffer |
| **3. A shared stage** | The member's side in the node (§5.1), `--join`, `--root`, `--fetch-files`, `live` for drags, the node's state in the Peers panel | Two instances and a node in a room: a prim one drags moves in the page while it's dragged; a third joins late and the page is unchanged; the node without the files gets them |
| **4. Materials and reuse** | §7.2, textures as files, the notes, meshes reused by hash, `EXT_mesh_gpu_instancing`, the limits | `test_data/materials.usda` shows its wood and steel; a material's color changed by a peer changes in the page; a MoonRay material shows its preview surface |
| **5. Presence, and picking** | Peers' selections, cameras, Follow; clicking, the outliner, the cameras' list | A peer's selection shows as a box in its color in the page; Follow tracks its camera |
| **6. Later** | Web Link in the app (§12), animation, curves and points, posed skeletons, dome lights, compression, Make Preview Surface (§7.3), glTF 2.1's references | |

Phase 1 is useful on its own: a link for any stage file. Phases 4 and 5 don't depend on each other.

## 15. Tests

- **`web_scene_export`** (usdcc_tests): a stage through `WebScene`, the scene file read back as
  JSON. A node per prim with its path, a mesh on its own prim's node, the implicit shapes have
  geometry, guide and render purposes are absent, an instanced mesh is written once, the buffers'
  hashes are their names.
- **`web_scene_changes`:** each row of §8.1's table gives what it says: a moved prim only a patch,
  a changed mesh one new buffer, a session-only change nothing.
- **`web_scene_materials`:** with the pack present, §4's three materials: two translated, one grey
  and in the notes, the packed image a file of its own. Skipped without the pack.
- **`page_server_files`** (usdcc_peers' tests): a file below a folder, a generated file with and
  without the token, the cache headers, a file sent in pieces arrives whole, `..` refused.
- **`stage_web_room`:** a guest on the link gets a snapshot; a change to the stage gives a patch,
  then a revision; no secret, no snapshot.
- **`node_process_view`:** `usdcc_node view` as a process on a test stage, a WebSocket in the test
  as the page. For phase 3, with two `SharedStages` in the test as `shared_stages_test.cpp` has.
- **By hand, in a browser:** the page beside the app's viewport on the same stage, a phone's
  width, and each browser once (Chrome, Firefox, Safari).

## 16. Not planned

- **Editing from the page.** A shared stage between usdcc instances is for that.
- **USD in the browser** (OpenUSD in WebAssembly). The page gets glTF, made by the node.
- **Translating any shading network to PBR** (§7.3).
- **Matching a renderer's picture.** That is a broadcast (§2).
- **A link the project hosts.** The node serves it; a tunnel or a reverse proxy takes it further,
  as for a broadcast ([VIEWPORT_BROADCAST.md](VIEWPORT_BROADCAST.md) §11.5).
- **AR and `<model-viewer>`.** A scene file is a standard glTF, so another viewer can open one;
  the page doesn't offer it.

## 17. Open questions

| # | Question | Recommendation |
|---|---|---|
| 1 | Our own writer, or a patch to the plugin's exporter? | Our own, for nodes and geometry (§4). The plugin for materials |
| 2 | Does a shared stage's host have to allow a web viewer? | Not at first: the node is a member like any other, says what it is (§5.1), and can be removed. A switch on the share, "No web viewers", if a studio asks |
| 3 | The scene's files: under a token in the URL, or over the WebSocket? | The token (§10.2): the browser caches and streams them. Over the WebSocket a frame is 16 MB at most and nothing is cached |
| 4 | The member's side in the node: `SharedStages` as it is, or split? | Try it as it is first (§5.1). Split when it needs a widget |
| 5 | three.js as its own files, or one bundle made once? | Its own files, with folders in `PageServer` (§10.1): no build step, and an update is a copy |
| 6 | Which time does the page show? | The time the stage opens at, in the first version. Then a peer's frame while following it, and playback (phase 6) |
| 7 | Do peers see who is looking at the page? | Later: the node's state can carry the guests' names |
| 8 | Scene files on disk, or kept in memory? | On disk, under the profile: a node that restarts serves the buffers it had, and a 1 GB scene isn't in memory twice |
| 9 | A download of the whole scene as one `.glb`? | Later. The pieces are all there; it is a matter of joining the buffers |
