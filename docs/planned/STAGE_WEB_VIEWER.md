# Stage Web Viewer (plan)

A web link for a stage. Whoever opens it sees the stage in 3D in a browser, with a camera of their
own and nothing to install, and sees it change as it's edited. An artist asks for one from usdcc:
**Share Web View**, on a `usdcc_node` ([RENDER_NODE.md](../in-progress/RENDER_NODE.md)) that is running
somewhere everyone reaches. The artist's instance turns the stage into glTF and sends it; the node
hosts the page under a link of its own and passes on what changes.

**Status:** planned 2026-11-29. Nothing is built. Two spikes ran the same day on macOS (§4):
exporting with the glTF plugin usdcc ships, and exporting materials alone with it. Changed later
that day: the instance that has the stage exports it and the node only hosts (§1, §5). Before, the
node was to join the shared stage's room and export it itself; that is now a later option (§17 #2).
"Checked" below means read in this repository or in the plugin's source, "measured" means a spike
tried it; everything else is an assumption until it's tried.

## 1. Decisions

- **The scene, not pixels.** The page gets geometry and materials and draws them itself. That is
  what [VIEWPORT_BROADCAST.md](../done/VIEWPORT_BROADCAST.md) decided against for a broadcast, and the
  reasons still hold there; §2 says when each one fits.
- **Whoever has the stage exports it.** The artist's instance has the stage composed, with its
  files, resolvers, plugins and unsaved edits. A node that exported it would need all of those
  made equal first. So the instance makes the glTF, and sends it.
- **The node hosts.** `usdcc_node view` keeps each view's files, serves the page, and passes
  changes on to the browsers. For a view an artist sends, it never opens a stage. The page stays
  up, showing the last scene, when the artist's instance closes.
- **Asked for from usdcc.** Share Web View, the node to share on, and a link comes back to copy.
  The instance reaches out to the node, in a room they are both in; the node needn't reach the
  artist's machine, and nobody is invited anywhere.
- **Any open stage,** not only a shared one. For a stage shared with peers
  ([SHARED_STAGE.md](../done/SHARED_STAGE.md)) the page follows everyone's edits, since they all arrive
  in the stage of the instance that sends.
- **A view per link.** Each has an id, a secret and a room for its pages, all behind the node's
  one web port.
- **A stage file too:** `usdcc_node view shot.usda`, where the node is the exporter. It is the
  first thing built, and what the tests use.
- **glTF 2.0, with one node per prim.** A scene file of JSON that names its buffers by URL, and
  buffer files named by the hash of their content. A change sends a new scene file and only the
  buffers that are new; the node and the browsers already have the rest.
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
| Cost per viewer | The host's GPU and upload | A download from the node, then the viewer's own GPU |
| A large stage | Works at any size | Up to what a browser loads (§10.4) |
| Materials | Exact | glTF's PBR, as close as the preview surface is |
| Assets leave the machine | No | **Yes**, to the node and to every browser with the link |
| With the artist's usdcc closed | Ends | Stays, as the last scene |

A broadcast is for showing a picture: a lighting review, a client. The web viewer is for looking
around a model or a layout while it's being worked on.

## 3. What's already there

*Checked* in this repository:

| Part | Where | Use here |
|---|---|---|
| A room that serves a page and a WebSocket on one port, with guests | `usdcc_peers`: `Room`, `PageServer` (`page_server.cpp`) | A view's room. `PageServer` needs changes, and several rooms must share a port (§10.1) |
| A page of the node's, in its own guests-only room | `QueueWeb` (`src/cpp/node/include/usdcc/node/queue_web.h`), `src/cpp/node/web/` | The pattern: `HostOptions::guests`, `pageDirectory`, a channel open to guests with a snapshot provider |
| A node that offers something in a room, and the app listing it | The queue server: the per-peer state `org.usdcc.render/queuer`, a direct channel for requests and answers, *Queue: <name>* in Render on (RENDER_NODE.md §4.4) | The same for a web view host (§8.3) |
| A node's room, key and trust | `usdcc_node queue --host-room`, `--join`, `--key-file`, `--trust`, `--trust-file` | The host's room, and whom it publishes for |
| Files sent to one peer, addressed by content, resumed | `Transfer`, `TransferInbox` ([PEERS.md](../done/PEERS.md) §7.3) | Buffers and textures to the node: one it has isn't sent again |
| A message only one peer can read | `Channel::sendPrivate()` (PEERS.md §6.2) | The link, back to the artist |
| A public address for a page behind a tunnel or proxy | Viewport Broadcast's setting (VIEWPORT_BROADCAST.md §11.5) | `--public-url` |
| The theme's tokens as CSS | `usdcc.css`, copied beside the page | The page's look |
| Peers' selections, cameras and frames on a shared stage | `PresenceHub` (`share/presence.h`) | Shown in the page (phase 5) |
| The glTF file format plugin, reading and writing | `usdGltf` in the `adobe-fileformats` pack ([USD_PLUGINS.md](../in-progress/USD_PLUGINS.md)), Apache-2.0 | Materials (§7) |
| MaterialX translation graphs and a baker | `libraries/bxdf/translation/` and `usdBakeMaterialX` in the OpenUSD build | Later (§7.3). *Not run* |

Not there: any glTF writing of usdcc's own, three.js, a page server that serves generated files,
two rooms on one port, and a way to ask a node for anything but a render.

## 4. What the spikes found

2026-11-29, macOS arm64, OpenUSD 26.08 with the pack's `usdGltf`, driven by
`usdcat --flatten <stage> -o <file>.glb`: flattening and then exporting.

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
 usdcc (the artist's)                    usdcc_node view                      browsers
 ┌──────────────────────┐   a room both  ┌──────────────────────────┐  HTTP   ┌────────┐
 │ stage ─► WebScene    │   are in       │ WebHost                  │  and a  │ page,  │
 │          │ scene,    │ ─────────────► │  view 8f3k2m: files,     │ ──────► │ three  │
 │          ▼ buffers,  │   open, scene, │   its room for guests    │  Web-   │ .js    │
 │   WebPublisher       │   files,       │  view c41x9p: ...        │  Socket │        │
 │          patches     │   patch, live  │  one web port, /v/<id>/  │         │        │
 └──────────────────────┘ ◄───────────── └──────────────────────────┘         └────────┘
   peers' edits arrive      opened: link,       or: a stage file, with
   in the stage as ever     need, watching      WebScene in the node
```

### 5.1 The exporter

`WebScene`, without widgets or rooms: a stage in, a scene out, and after each change of the stage
what is new. It runs wherever the stage is: in the artist's instance, or in the node for a stage
file. §6 to §8.1.

- **Reading on the main thread, the rest on a worker.** The composed values are read where the
  stage lives; a `VtArray` copy shares its data, so that costs nothing. Triangulating, hashing and
  writing files happen off it, so sharing a web view doesn't make the artist's usdcc stutter.
- **Unsaved edits, the session layer, a shared stage's live layer** are all in what it reads: the
  page shows the stage as the instance has it.

### 5.2 The publisher

`WebPublisher`, in the artist's instance: one per shared view. It asks a host for a view, sends
`WebScene`'s scenes, files and patches there, and knows the link. §8.3.

### 5.3 The host

`WebHost`, in the node: the views. For each, its files, its last scene, a room for its pages
(§8.2), and who published it. It reads no USD and no glTF: a scene is a file it stores and names
to the pages. A view is fed through one small interface (a scene with the files it names, a patch,
a live update), which the room's messages call for an artist's view and `WebScene` calls directly
for a stage file.

### 5.4 The page

In the browser, a guest in its view's room. §9.

## 6. The scene as glTF

### 6.1 The files

| File | Holds | Changes |
|---|---|---|
| `scene-<rev>.gltf` | Nodes, meshes' accessors, materials, cameras, lights. JSON, a kilobyte or so per mesh | A new one per revision (§8) |
| `g-<hash>.bin` | A buffer: one large mesh, or many small ones | Never. New content is a new file |
| `t-<hash>.png`, `.jpg` | A texture | Never |

- **A buffer per large mesh.** A mesh of 256 KB or more has a file to itself.
- **Small meshes share buffers,** up to 4 MB each, in the stage's order: 5,000 small meshes are two
  files, not 5,000 requests. A small mesh that changes is written to a new file of its own; the
  shared files are packed again only when the scene is built from nothing.
- **A mesh's own hash** is in its `extras`, apart from the file's name, so the page can tell a mesh
  it already has wherever its bytes are (§9).
- **Where they are kept:** the exporter writes them under the profile's data folder,
  `web/out/<view>/`, and removes what the last scenes don't name. The host keeps each view's under
  `--state`, one copy of a file however many views name it.

### 6.2 Nodes

- **One node per prim** that is drawn or has a transform: Xform, Scope, Mesh, the implicit shapes,
  Camera, the lights, and instance proxies. A mesh is on its own prim's node, never its parent's.
- **`extras.path` is the prim's path.** That is the identity everything else uses. `name` is the
  prim's name, for other viewers; three.js changes names to make them unique, so the page reads
  `extras` (which it finds in `userData`).
- **The matrix** is the prim's local transformation at the stage's time (§17 #7).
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
  ([VIEWPORT_DISPLAY.md](../done/VIEWPORT_DISPLAY.md) §3.1). Render and guide are left out. A stage with
  proxies is then as light in the browser as it is in the viewport.
- **Invisible prims** have a node, hidden, and no mesh until they're shown.
- **Inactive prims and unloaded payloads** aren't in the scene: the page shows what the instance
  has loaded. For a stage file the node loads every payload.
- **A mesh over the limit** (§10.4) is a box of its extent, and the page says so.

## 7. Materials

### 7.1 Which network

The surface a material has for the **universal render context**: `outputs:surface`. It is what
Storm draws, what every renderer without nodes of its own falls back to, and what a material made
in the Material Editor keeps beside a renderer's network ([MOONRAY.md](../done/MOONRAY.md) §7.7). So a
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

How the exporter uses it, through USD's own export call and nothing private:

1. Copy the stage's Material prims, flattened, into a layer of their own, renamed `m0`, `m1`, ...
   so the names are unique and the result is matched by name.
2. Export that layer to a `.gltf` in a temporary folder.
3. Take `materials`, `textures`, `samplers` and `images` from the result into the scene, with
   their indices shifted. Each image is cut out of the result's `.bin` into `t-<hash>.<ext>`.
4. Do it again only when something under a Material prim changes.

- **Without the pack,** or with materials turned off (§11, §12): display colors and a neutral
  grey.
- **A material the plugin skips** (no universal surface) gets the same grey, and is in the page's
  list of approximated materials.
- **Textures** larger than `--max-texture` (2048) are scaled down. UDIM sets and formats a browser
  can't show (EXR, TX) are *not looked at yet*: until they are, such an input is its constant.

### 7.3 Materials without a preview surface

In order, none of it in the first phases:

1. **Grey, and listed.** §7.2.
2. **Make Preview Surface,** an action in the Material Editor ([MATERIAL_EDITOR.md](../done/MATERIAL_EDITOR.md))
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

`WebScene` listens to the stage's `UsdNotice::ObjectsChanged`. An undo step is one notice, and so
is a peer's batch on a shared stage, which `StageSync` applies in one change block. Changes are
gathered for 100 ms, then sorted:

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
- **A revision** is a new `scene-<rev>.gltf` and the files it names that are new. The page loads
  it; the buffers it had come from the browser's cache, and from phase 4 on the meshes it had
  aren't even parsed again (§9).
- **While a gizmo is dragged** (an edit session is open, or a peer's previews arrive), the
  patches go out as `live`: at most 20 a second, and one that is late is dropped for the next.
  The patch at the drag's end is the one that counts.
- **The whole stage is never flattened.** The exporter reads composed values prim by prim, and a
  resync re-reads its subtree only.
- **Revisions are at most two a second.** Patches aren't held back.
- **Nobody watching:** the host says so (§8.3), and the exporter only notes that something
  changed. When the first page joins it gets the last scene at once, and the exporter catches up.

### 8.2 The host and its pages

Each view has a room for guests. Two channels, both open to guests:

| Channel | Delivery | Messages to the page |
|---|---|---|
| `org.usdcc.web/page` | Ordered | `snapshot {name, rev, scene, files, patches, live, since, accent, notes}` on joining; `scene {rev, scene, notes}`; `patch {rev, nodes: {<path>: {matrix?, visible?}}}`; `state {live, since}`; `closed {reason}` |
| `org.usdcc.web/page/live` | Latest only | `live {rev, nodes: {<path>: {matrix}}}`: every node a drag has moved since `rev`, so a dropped one loses nothing. From phase 5, `presence {peers}` |

- **`rev`** is the exporter's count of scenes and patches. A `live` for a revision the page isn't
  at yet waits.
- **Joining late:** the host keeps the last scene and every patch since it, folded into one map by
  prim path. The snapshot names the scene and carries that map, so the host never rewrites a scene
  file and never has to understand one.
- **`files`** is the token the scene's files are served under (§10.2).
- **`state`** says whether the publisher is there: `live: false, since: <time>` once it has gone,
  and the page says "not live since 14:02".
- **`notes`** is what the page tells the viewer: approximated materials, prims left out, meshes
  over the limit.
- **From the page:** nothing, in the first version.

### 8.3 The instance and the host

They meet in a room both are in: the host's own (`--host-room`, found on this machine or network
when public, else joined by its link), or one the node joined (`--join`), such as the studio's
room on a hub (PEERS.md §9). There the node is a member like any other, a robot among the people,
and says what it offers.

| Name | Kind | What |
|---|---|---|
| `org.usdcc.web/host` | Per-peer state, the node's | `{name, views, maxViews, maxViewBytes}`. No links |
| `org.usdcc.web/views` | Direct | The requests and answers below |
| `org.usdcc.web/live` | Latest only, to the node | `live/<view> {rev, nodes}` |
| `org.usdcc.web/files` | Transfers | Buffers and textures, as bundles |

| From | Message | Then |
|---|---|---|
| Instance | `open {name, view?}` | The host makes a view, or takes up `view` again if this key published it. It answers `opened {view, link}`, sealed for the instance's key, or `refused {reason}` (not trusted, too many views) |
| Instance | `scene {view, rev, scene, files: [{name, size}], notes}` with the scene file as the message's bytes | The host answers `need {view, rev, files}`: the names it doesn't have. The instance sends those as one transfer. With every file there, the host tells the pages |
| Instance | `patch {view, rev, nodes}` | Kept in the view's map, and passed to the pages |
| Instance | `live/<view> {rev, nodes}` | Passed to the pages, kept nowhere |
| Host | `watching {view, guests, names}` | When the number of pages changes. At 0 the exporter rests (§8.1) |
| Instance | `close {view}` | The view's pages get `closed`, its link stops, its files go unless another view names them |
| Host | `closed {view, reason}` | Expired, over a limit, or removed by an admin |
| Instance | `list` | `views [{view, name, link, guests, live, bytes}]`: this key's views, for an instance that started again |

- **A scene over 12 MB** goes as a file in the transfer, not as a message's bytes.
- **A revision reaches the pages only when it is whole.** Patches that arrive for a later revision
  wait behind it.
- **The publisher leaves** (usdcc closes, the stage closes, the connection breaks): the view stays
  as it is, `live: false`. The same key's `open {view}` takes it up again, with a new scene.
- **Stop Web View** is `close`. Closing the stage or usdcc is not: the link someone was given
  shouldn't die because the artist went home.
- **Through someone else's room** (a hub): the room's host passes the scene on and could read it,
  as it could any message that isn't sealed. In the node's own room nobody is in between.

## 9. The page

`src/cpp/node/web/view/`: plain HTML, CSS and JavaScript with `usdcc.css`, no framework and no
build step, as the queue's page.

- **three.js** (MIT), a fixed version, copied into the repository with its licence
  ([RELEASE.md](../RELEASE.md) §6): the module, `GLTFLoader`, `OrbitControls`, `RoomEnvironment`.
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
- **Live or not:** a dot, and "not live since 14:02" from `state`.
- **Notes:** what `notes` says, behind a small badge.
- **Down to a phone's width,** dark only, the app's tokens and accent, as RENDER_NODE.md §4.5.
- **Phase 5:** on a shared stage, each peer's selection as a box in its color, each peer's camera
  as a frustum, and Follow. The publisher sends them from `PresenceHub`, with the artist's own.

## 10. Serving and access

### 10.1 One port, many views

A room listens on a port of its own, and `PageServer` serves one page folder's files by plain
name, whole, with `Cache-Control: no-store` and one request per connection. *Checked.* Needed:

1. **Several rooms behind one port.** The host listens once and hands each connection on by its
   path: `/v/<view>/` is that view's page, `/v/<view>/ws` its WebSocket, `/v/<view>/f/...` its
   files. So a room must take connections it didn't accept itself, and `PageServer` must answer
   under a prefix. One firewall rule and one proxy rule for every view there will ever be. A port
   per view would need neither change and is the fallback, with a range of ports to open.
2. **Folders below the page folder,** each part a plain name, for three.js's modules.
3. **A folder of generated files,** at `f/<token>/<file>` (§10.2), with
   `Cache-Control: private, max-age=31536000, immutable` for the hashed names. A file is served
   for a view only if one of its last scenes names it.
4. **Large files sent in pieces,** not read whole into one write.
5. **The types** `.gltf` (`model/gltf+json`), `.bin`, `.jpg`, `.webp`.

More than one request per connection would help a scene of many files. Not at first: §6.1's
shared buffers keep the count low.

### 10.2 The link, and who sees the scene

```
http://<node>:8080/v/8f3k2m/#s=<secret>
https://views.studio.example/v/8f3k2m/#s=<secret>        with --public-url
```

- **A view's id** is random, and so is its secret; both are made by the host and kept in
  `--state`, so the link survives the node starting again.
- **The page itself is served to anyone** who reaches the port, as every guests' page is: the
  secret is in the link's `#`, which no request carries. The scene must not be.
- **The scene's files are under a token:** 32 random hex characters per view, that only the
  `snapshot` names, and the snapshot is sent only after the secret. Without the token every file
  is a 404.
- **`--public-url`** is the address of a reverse proxy or tunnel in front of the node. The links
  are made with it, and its origin may open the WebSocket, as VIEWPORT_BROADCAST.md §11.5.
- **On a plain `http://` link nothing is encrypted** (PEERS.md §16 question 11). Behind an HTTPS
  proxy for anything but a closed network.
- **Whoever has the link has the geometry and the textures.** That is the feature. Share Web
  View says so the first time (§12).

### 10.3 Whom the host publishes for

- **`--trust` and `--trust-file`,** fingerprints, as `serve` (RENDER_NODE.md §4.2). Anyone else's
  `open` is `refused`. A web view takes the node's disk and its address.
- **`--admin`** fingerprints may list and close anyone's views.
- **A view is its publisher's:** only that key sends to it, takes it up again, or closes it.
- **The artist's side:** the node's name and key are shown before the first upload to it, with
  **Always for this host**.

### 10.4 Limits

| Limit | Where | Default | Over it |
|---|---|---|---|
| A mesh | The exporter | 64 MB | The mesh is a box of its extent |
| A scene's buffers and textures | The exporter, and the host's `--max-view` | 1 GB | The largest meshes become boxes until it fits; a host refuses the scene |
| A texture's side | The exporter | 2048 pixels | Scaled down |
| Views | The host's `--max-views` | 50 | `refused` |
| A view nobody published to | The host's `--expire` | 7 days | `closed`, its files removed |
| Pages on a view | Its room's guest limit | | Refused |

No compression at first. Later, in this order: positions and normals quantized
(`KHR_mesh_quantization`, half the size, nothing to decode), then meshopt
(`EXT_meshopt_compression`), which three.js reads with a small decoder.

## 11. Running the node

```
usdcc_node view --web 8080 [--public-url https://views.studio.example/]
                [--host-room "Web views" [--port 47910] [--public | --local]] [--join <link>]...
                [--trust abcd-efgh]... [--trust-file artists.txt] [--admin abcd-efgh]...
                [--key-file view.key] [--name "Review server"] [--state D:/usdcc-views]
                [--max-views 50] [--max-view 1GB] [--expire 7d]
usdcc_node view shot.usda [more.usda]... --web 8080 [--no-materials]
```

- **The first form hosts** what artists send. `--host-room` hosts the room they find it in and
  prints its link; `--join` puts it in a room that exists. It prints its fingerprint, for the
  artists to check.
- **The second shows files:** a view each, the node exporting them, reloaded when a layer changes
  on disk. It prints each link. Both forms together work: one node, one port.
- **`--no-gpu`** works: nothing here draws.
- **Ctrl+C** saves the views and leaves the rooms. The pages lose their connection and join again
  when the node is back; their links hold.
- **Profile, key file, joining again after a lost room:** as `serve` and `queue`.

## 12. In usdcc

- **Share Web View** on the current stage: in the stage's menu, and in the Peers panel's section
  for a shared stage. It lists the hosts in the rooms this instance is in, by name, as Render on
  lists the queues, and **Find a Host…** to join a host's room by its link. A host's room joined
  that way is joined again when usdcc starts (PEERS.md §5.3).
- **The first time on a host:** "Share a web view of shot_012 on Review server (key abcd-efgh)?
  Its geometry and textures are sent there, and anyone with the link can see them."
- **While it uploads:** a progress line, then a toast with **Copy Link**.
- **Web Views,** a section in the Peers panel: each view with its stage, its host, who is
  watching, live or uploading, **Copy Link**, **Open in Browser**, **Stop Web View**. After a
  restart it is filled from the hosts' `list`; a view whose stage is open again is offered to
  take up.
- **On a shared stage** anyone who has it open may share a web view of it; the room is told with
  a notification, "Anna shared a web view of shot_012" (PEERS.md §10.2). Whether the stage's host
  can forbid it is §17 #3.
- **Settings > Peers > Web Views:** the mesh, scene and texture limits (§10.4), and materials
  through the plugin, on or off.
- **Python,** later: `usdcc.web.share(stage, host="Review server")` gives the link.
- **No node at all,** later: the instance hosts the view itself, **On This Machine** in the list
  of hosts. `WebHost` needs nothing the app hasn't got; the page then ends with usdcc.

## 13. The code

| Part | Where | Links |
|---|---|---|
| `WebScene`, the glTF writer | `usdcc/usd/web/web_scene.h`, in `usdcc_usd` | USD, Qt Core. `HdMeshUtil` and `GeomUtil` from OpenUSD |
| Materials through the plugin | `usdcc/usd/web/web_materials.h`, in `usdcc_usd` | `SdfLayer::Export`; no header of the plugin's |
| `WebHost`, a view's room, the names of §8.2 and §8.3 | `usdcc_web`, a new library | `usdcc_peers`, Qt Core and Network. No USD, no widgets |
| `WebPublisher` | `usdcc/usd/share/web_publisher.h`, in `usdcc_usd_ui` beside `SharedStages` | `usdcc_usd`, `usdcc_web` |
| Share Web View, the Web Views section | `usdcc_usd_ui` | |
| Rooms behind one port, `PageServer`'s changes | `usdcc_peers` | |
| The `view` command | `src/cpp/node/src/view_command.cpp` | `usdcc_web`; `usdcc_usd` for a stage file |
| The page, three.js | `src/cpp/node/web/view/`, copied to `node-web/view/` | |

The scene file is written with Qt's JSON, the buffers by hand: no glTF library is needed to write
one.

## 14. Phases

| Phase | Builds | Done when |
|---|---|---|
| **0. Spikes** (two done, §4) | A page that loads a hand-made `scene.gltf` with two buffers in three.js; the plugin's materials spliced into it; `loadMesh` in a plugin (§9) | The page shows it with its textures; a second revision reuses a mesh without fetching or parsing it, or we know it must be read by our own code |
| **1. A file** | `WebScene` for meshes, implicit shapes, transforms, display colors, instances, cameras; the files of §6.1; `WebHost` with one view on a port of its own; `PageServer`'s folders, files under a token and pieces; the page with orbit and Frame; `usdcc_node view <file>` | A browser on the link shows `test_data/cube_and_sphere.usda` and a stage of 5,000 meshes; a file without the token is a 404; the million-point mesh loads |
| **2. Live** | The notices sorted (§8.1), `patch`, `scene`, the host's map for late joiners, reloading a changed file | Editing the file's transform moves the object in the page without a reload; adding a prim shows it; one changed mesh fetches one new buffer; a page that joins after ten patches is where the others are |
| **3. From usdcc** | Rooms behind one port (§10.1), the host's room, trust and state (§10.3, §11), the messages of §8.3 with the files as transfers, `WebPublisher` with its worker, Share Web View and the Web Views section, `live`, `watching`, `--public-url`, `--expire` | An instance shares a stage on a node process and gets a link; a browser on it follows edits and a drag; a second view on the same port can't see the first's files; with usdcc closed the page stays and says so; started again, usdcc takes the view up at the same link; an untrusted key is refused |
| **4. Materials and reuse** | §7.2, textures as files, the notes, meshes reused by hash, `EXT_mesh_gpu_instancing`, the limits | `test_data/materials.usda` shows its wood and steel; a material's color changed in usdcc changes in the page; a MoonRay material shows its preview surface |
| **5. Presence, and picking** | On a shared stage, peers' selections, cameras and Follow; clicking, the outliner, the cameras' list | Two instances share a stage and one shares a web view: the other's edits and its selection, as a box in its color, show in the page |
| **6. Later** | Hosting in usdcc itself (§12), Python, animation, curves and points, posed skeletons, dome lights, compression, Make Preview Surface (§7.3), glTF 2.1's references, a node that follows a shared stage by itself (§17 #2) | |

Phases 1 and 2 are useful on their own: a link for any stage file. Phases 4 and 5 don't depend on
each other.

## 15. Tests

- **`web_scene_export`** (usdcc_tests): a stage through `WebScene`, the scene file read back as
  JSON. A node per prim with its path, a mesh on its own prim's node, the implicit shapes have
  geometry, guide and render purposes are absent, an instanced mesh is written once, the buffers'
  hashes are their names.
- **`web_scene_changes`:** each row of §8.1's table gives what it says: a moved prim only a patch,
  a changed mesh one new buffer, a session-only change nothing; with nobody watching, nothing is
  written.
- **`web_scene_materials`:** with the pack present, §4's three materials: two translated, one grey
  and in the notes, the packed image a file of its own. Skipped without the pack.
- **`page_server_files`** (usdcc_peers' tests): a file below a folder, a generated file with and
  without the token, the cache headers, a file sent in pieces arrives whole, `..` refused.
- **`rooms_on_one_port`:** two rooms under two paths: each page gets its own room, a guest of one
  hears nothing of the other, a path of neither is a 404.
- **`web_host_views`** (no USD): a publisher and a host in one process, joined in a room. `open`
  and its sealed link, `scene` and `need` (a file the host has isn't asked for), a page joining
  late gets the scene and the folded patches, the publisher leaving gives `live: false`, taking
  the view up again, `close`, an untrusted key, another key can't send to the view, `--expire`.
- **`node_process_view`:** `usdcc_node view` as a process, on a file and as a host with an
  instance's `WebPublisher` in the test; a WebSocket in the test as the page. Killed and started
  again: the link holds.
- **`web_view_section`** (usdcc_ui_tests): Share Web View lists a host in the room, the question
  the first time, the link in the section, Stop Web View.
- **By hand, in a browser:** the page beside the app's viewport on the same stage, a phone's
  width, and each browser once (Chrome, Firefox, Safari).

## 16. Not planned

- **Editing from the page.** A shared stage between usdcc instances is for that.
- **USD in the browser** (OpenUSD in WebAssembly). The page gets glTF.
- **Translating any shading network to PBR** (§7.3).
- **Matching a renderer's picture.** That is a broadcast (§2).
- **A link the project hosts.** A studio's node serves it; a tunnel or a reverse proxy takes it
  further.
- **Accounts for viewers.** The link is the key, as for every guests' page.
- **AR and `<model-viewer>`.** A scene file is a standard glTF, so another viewer can open one;
  the page doesn't offer it.

## 17. Open questions

| # | Question | Recommendation |
|---|---|---|
| 1 | Our own writer, or a patch to the plugin's exporter? | Our own, for nodes and geometry (§4). The plugin for materials |
| 2 | Should a node also follow a shared stage by itself, as a member that only watches? | Later, if a studio wants a page nobody has to start. It needs the stage's files, resolvers and plugins equal on the node, the member's side of `SharedStages` without the app, and the room's link given to the node. Sending from an instance needs none of that |
| 3 | May any member publish a shared stage to the web, or only with its host's say? | Any member at first, with the room told (§12): a member has the files anyway. A switch on the share, "No web views", if a studio asks |
| 4 | Several views on one port, or a port each? | One port (§10.1). A port each only if rooms behind one port turn out to be more than the two changes it looks like |
| 5 | The scene's files: under a token in the URL, or over the WebSocket? | The token (§10.2): the browser caches and streams them. Over the WebSocket a frame is 16 MB at most and nothing is cached |
| 6 | three.js as its own files, or one bundle made once? | Its own files, with folders in `PageServer`: no build step, and an update is a copy |
| 7 | Which time does the page show? | The instance's current frame when the scene is made, in the first version. Then playback (phase 6) |
| 8 | Could the Python hub host views, as it hosts rooms? | It could: a host reads no USD. Not at first; one implementation until the messages have settled |
| 9 | A view's files when two artists publish the same asset? | One copy on the host, by hash (§6.1). Nothing to do |
| 10 | A download of the whole scene as one `.glb`? | Later. The pieces are all there; it is a matter of joining the buffers |
