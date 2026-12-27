# Dropping Files into usdcc

Drag a file from Finder or Explorer onto a viewport, the Outliner, the Attribute Editor, the
Layer Editor or the window. What happens depends on where it lands, never on a dialog. A USD file
gets a reference. Any other format goes through the import in [MESH_IMPORT.md](MESH_IMPORT.md)
first.

**Status:** planned 2026-11-29, all four phases built: USD files onto the Outliner and a
viewport, other formats through the import (§8.1), the drop menu and the other targets
(§8.2). §8.1 and §8.2 say what the code does where it differs from the plan above them. A
real drag from the file manager hasn't been tried: every test sends the drag's events.

## 1. Decisions

- **The target decides what a drop means.** Each place has one meaning (§2). There's no dialog
  on a drop.
- **Modifiers:**
  - a plain drop adds a **reference**
  - **Shift** adds a **payload**
  - **⌥ / Alt** opens a small drop menu with every option (§5)
- **The selection never decides where a drop goes.** The Outliner uses the row under the cursor.
  The viewport uses the stage's default prim, at the point under the cursor (§3).
- **What will happen is shown before the drop:** the Outliner's drop indicator and drop note,
  the viewport's overlay (§3.3).
- **One undo step per drop,** however many files. The new prims are selected afterwards.
- **A drop is always a copy, never a move.** usdcc accepts it as `Qt::CopyAction`, so Explorer,
  which offers a move when Shift is held, never deletes the file it dragged (§6).

## 2. Where a drop goes

| Dropped onto | What it does |
|---|---|
| A viewport | A new prim under the default prim, placed at the point under the cursor (§3) |
| The timeline's ruler | A sound: a new prim under the default prim, from the frame under the cursor. Files without a sound among them are the window's |
| An Outliner row | A new **child** of that prim |
| Between two Outliner rows | A new prim at that position, as a sibling |
| The Outliner's empty space | A new prim at the root of the stage |
| The Composition section of the Attribute Editor | Adds the arc **to the prim being shown**, no new prim |
| An asset field (a texture, a reference's file) | Sets that path |
| The Layer Editor | Adds the file as a **sublayer**, at the drop indicator's position |
| The window where no panel takes it, or a viewport with no stage | **Opens** the file as a stage, as File > Open Stage does |

The rows that make a new prim follow the Outliner's drag-to-move rules
([OUTLINER_REPARENT.md](OUTLINER_REPARENT.md) §1): onto a row, between rows, onto the empty space.
Composition (adding to an existing prim) has its own target in the Attribute Editor, where the
prim's arcs are already listed ([COMPOSITION_ARCS.md](COMPOSITION_ARCS.md) §4). From the Outliner
it's the ⌥ menu's "Add reference to <prim>".

Files that aren't stages or meshes have their own meaning:
- A sound (`.wav`, `.mp3`, `.flac`, `.m4a`) onto the ruler, the Outliner or a viewport becomes a
  `SpatialAudio` that plays it ([AUDIO.md](../in-progress/AUDIO.md) §3.2).
- An image onto an asset field sets the path.
- An image anywhere else is refused, with a note.
- A `.py` file onto the Script Editor opens it (later, §9).

## 3. The viewport

### 3.1 The parent

The stage's `defaultPrim`, or the root when it has none. Not the selection, because:
- When a file comes from Finder, the user is looking at where it lands, not at what's selected.
  The selection may be minutes old, or a prim that's off-screen.
- Not the prim under the cursor either. Dropping a chair onto a table shouldn't put the chair
  inside the table.
- A wrong parent is one drag to fix in the Outliner. A drop into a surprising place isn't.

In variant edit mode the Create menu's rule applies ([CREATE_MENU.md](CREATE_MENU.md) §3): the
default prim if it's inside the variant being edited, otherwise the variant's prim.

### 3.2 The position

- **The surface under the cursor:** a pick at the drop point. `ToolContext::pickPrim` returns only
  a path today (`tool.h:128`), so this adds `pickPoint`, the world-space hit point from the same
  `TestIntersection()` (`hydra_viewport_window.cpp:1388`). The new prim sits on that point.
- **A miss:** the ground plane through the origin, for the stage's `upAxis`.
- **Looking at the horizon,** with no hit on the ground plane either: the origin.
- The position is a `xformOp:translate` on the new prim, in its parent's space. It's authored
  before the import's units/axis correction op ([MESH_IMPORT.md](MESH_IMPORT.md) §5), so moving
  the prim later doesn't fight the correction.
- **Several files at once** land at the same point, each one stepped by the previous one's
  extent along the view's right axis, so they don't overlap.

### 3.3 The overlay

While a drag is over the viewport, the HUD ([VIEWPORT_HUD.md](VIEWPORT_HUD.md)) shows a small
marker at the drop point and a line near the cursor:

```
Reference "chair.usd" → /World  at (1.2, 0, 3.4)
Payload "chair.usd" → /World  at (1.2, 0, 3.4)        (Shift held)
Import "Helmet.glb" → /World  at (1.2, 0, 3.4)
Can't drop here: /World is an instance proxy
```

The pick runs on drag-move at most every 50 ms, not on every event.

### 3.4 Drags into a native window

*Checked:* the viewport is a `QWindow` inside `QWidget::createWindowContainer()`
(`viewport_view_panel.cpp:787`), not a widget. A `QWindow` gets `QDragEnterEvent`,
`QDragMoveEvent` and `QDropEvent` through `event()`, but it has no `setAcceptDrops()`. So
`HydraViewportWindow::event()` handles them and passes them to the panel. *Built so, and not
yet seen with a real drag:* a test sends the window the events Qt would, which shows what it
does with them and not that each system's drag reaches a native child window (§8.1).

## 4. Modifiers

| Held at the drop | Result |
|---|---|
| Nothing | Reference |
| **Shift** | Payload |
| **⌥ / Alt** | The drop menu (§5) |

- **The modifiers are read at the drop** (`QDropEvent::modifiers()`), and on each drag-move for
  the overlay. *To check:* on macOS, a drag may only update when the mouse moves, not when a key
  is pressed. If so, the overlay lags until the cursor moves, but the drop itself still reads the
  right modifier.
- **Why these keys:**
  - Finder and Explorer give ⌥/Alt (copy), ⌘ (link) and Ctrl (copy, on Windows) their own
    meanings during a drag. Shift is free in Finder.
  - In Explorer, Shift asks for a move, which is why the drop is always accepted as a copy (§6).
- **Converting a file** to a payload, or back, after the drop: the Composition section's ⋮ menu
  ([COMPOSITION_ARCS.md](COMPOSITION_ARCS.md) §9).
- **A non-USD file** follows the import's default mode (convert or live,
  [MESH_IMPORT.md](MESH_IMPORT.md) §3). Shift makes its arc a payload either way.

## 5. The drop menu (⌥ / Alt)

A popup at the cursor, after the drop. It isn't a dialog: one click and it's gone, and Esc
cancels. The plain drop's meaning is first and bold:

```
Drop "chair_model.usd" on /World/Chair
  ▸ Reference as child
    Payload as child
    ─────────
    Add reference to Chair
    Add payload to Chair
    ─────────
    Add as sublayer
    Open as stage
```

- **"to Chair"** entries appear only when the drop is onto a prim, in the Outliner or the
  viewport. In the viewport, ⌥ makes the menu name the prim under the cursor, so it's also how
  to compose onto an existing prim there.
- **A sound** gets "Add as child" alone: it is no arc, and opens as nothing.
- **A non-USD file** gets "Import as child", "Reference live as child" and the same
  "to Chair" pair, but not "Add as sublayer".
- **Entries that can't apply** are disabled, with the reason as a tooltip (§7).

### 5.1 Adding to an existing prim

- **No `defaultPrim` in the file:** the arc needs a target prim. The menu entry says
  "to Chair (as /First)", using the first root prim, and the notification repeats it. A file
  with no root prim at all disables the entry.
- **Clashing types:** if `/World/Chair` is a `Mesh` and the file's root is an `Xform`, the
  stronger opinion wins without a word. The menu entry gets a ⚠ and the tooltip says which type
  will win.
- **The edit target** gets the arc, through `prim_actions::addArc()`, after the prepended
  entries there are, as the Composition section's + does.

## 6. Accepting a drop

- **What's accepted:** `QMimeData::hasUrls()` with local files. A remote URL (`http`, `s3`) is
  accepted when one of the asset sources ([ASSET_SOURCES.md](../in-progress/ASSET_SOURCES.md)) handles it.
- **The action:** `event->setDropAction(Qt::CopyAction)` and `accept()`, whatever the source
  offered. A `MoveAction` from Explorer would delete the dragged file.
- **The path:** written relative to the edit target's layer when that layer is saved and the file
  is on the same volume, as the Composition section's + does. Otherwise absolute.
- **The Outliner** uses `InternalMove` today (`outliner_view_panel.cpp:101`), so external drops
  are refused. It moves to `DragDrop`, and its `dropEvent` tells its own rows (a move,
  [OUTLINER_REPARENT.md](OUTLINER_REPARENT.md)) from files (this plan). Its existing drop note
  (`m_dropNote`) says what a file drop will do.
- **The Layer Editor's tree** refuses everything but a reorder (`layer_editor_view_panel.cpp:145`).
  It accepts files too.

## 7. Where a drop isn't allowed

The same checks as creating and moving: `prim_actions::isEditable()` and `whyNotDrop()`. Not:
- onto an instance proxy
- onto an inactive or unloaded prim
- onto a prim outside the variant being edited
- into a layer that can't be edited

The Outliner shows the reason in its drop note, the viewport in its overlay, and the cursor is
the "no" cursor. A drop that's refused does nothing.

Several files where some can't be read (a missing plugin, a broken file): the readable ones go
in, and the notification lists the others with the reason. All of them, or none, are one undo
step.

## 8. Phases

| Phase | Work | Tests |
|---|---|---|
| **1. Viewport and Outliner, USD files** | §3 and §6 for `.usd*`: the viewport's drag events (§3.4, checked first), `pickPoint`, the overlay; the Outliner's `DragDrop`; reference and Shift for payload; names, undo, selection | Drops onto a row, between rows, onto empty space; the viewport's parent and position on a hit, on a miss, at the horizon; Shift; a refused target; undo |
| **2. Other formats** | Non-USD files through `importAsset()` ([MESH_IMPORT.md](MESH_IMPORT.md) phase 2), with the settings' defaults | A `.glb` dropped onto a row converts and references |
| **3. The drop menu** | §5 with §5.1's checks | Each entry; the missing defaultPrim and the clashing type |
| **4. The other targets** | The Attribute Editor's Composition section and asset fields, the Layer Editor, the window | A sublayer at the indicator's position; an asset field set; a stage opened |

### 8.1 What phases 1 and 2 have

`usdcc/usd/file_drop.h` (in `usdcc_usd_ui`, tests in `tests/file_drop_test.cpp`) is the drop
itself, apart from where it came in:

```cpp
Plan    plan(stage, files, target, modifiers);   // what it would do, or why not: for the hover
Dropped drop(stageManager, undo, stage, files, target, modifiers);   // one undo step
void    dropInteractively(...);                  // the same, converting off the UI thread
```

A `Target` is the parent, the row among its children, and for a viewport the point and the
direction the next files step along.

- **A USD file** is `mesh_import::place()`'s reference: an Xform named after the file, with
  kind `component`, the path relative to the edit target's layer where it can be. Shift makes
  the arc a payload.
- **Another format** follows Settings > Import: converted beside the stage, copied into it, or
  referenced live, and Alembic referenced whatever the setting, as File > Import does. In a
  stage that isn't saved there's no folder to convert into, so the file is referenced live:
  a drop asks nothing. The conversion runs off the UI thread, sharing File > Import's code
  (`mesh_import::convertInBackground()`), so one runs at a time.
- **A sound** becomes a `SpatialAudio` named after the file, with the path as for a USD file. It starts at
  the frame shown, or at the target's `time`, which the ruler gives. In a viewport it is `spatial`, on the
  point; elsewhere `nonSpatial`, with no transform. Among other files it goes in with them, in one step, and
  Shift means nothing to it. The step is "Add song".
- **What nothing reads** is refused: an image with a line saying it goes onto a texture's
  field, anything else with "no plugin reads it". With readable files among them those go
  in, and the notification lists the rest.
- **The step** is "Reference chair", "Payload chair", "Import Helmet", or "Drop 3 Files", with
  the row's position, the point and the new selection in it. The stage dropped on becomes
  the current one (§9, question 1).
- **The point** (§3.2) is `xformOp:translate` ahead of the prim's other ops, in its parent's
  space. A file whose own prim has that op keeps it, and the drop's is
  `xformOp:translate:drop`. Each further file is stepped along the view's right axis by the
  world extent of the one before.

**The Outliner** (`tests/outliner_drag_test.cpp`): the tree is `DragDrop`, and
`UsdPrimTreeModel` takes "text/uri-list" beside its own rows through a hook the panel sets
(`setForeignDrop()`), as the model doesn't know what a file means.

- **Its own rows** are still only moved: the model's drag actions are the move alone.
- **A drag of files** is answered as a copy after every drag event, whatever it offers.
- **The drop note** says what a drop of files will do, not only why one is refused.
- **The keys** are given to the model by the view's drag events (`setDropModifiers()`), not
  read from the keyboard, so a test gives them.
- **A drag of rows now says which stage it is of** ([CROSS_STAGE.md](../in-progress/CROSS_STAGE.md) §3):
  `InternalMove` kept another stage's rows out, `DragDrop` doesn't. Rows of another usdcc
  are refused, with a note to copy and paste. Rows of another stage are copied or
  referenced, through the same hook as files (§11.3 there).

**The viewport** (`tests/viewport_file_drop_test.cpp`): `HydraViewportWindow` answers the drag
events through a `DropHandler` its panel sets, and finds the place
(`dropPlaceAt()`: the surface hit, the ray, the view's right axis) at most every 50 ms.

- **The parent** is `file_drop::viewportParent()`: the default prim, else the root. A default
  prim nothing can be made under (inactive, part of an instance) also gives the root.
- **The note and the marker** are the HUD's (`HudInput::dropNote`, `dropMarker`): the note in
  place of the rollover beside the cursor, shown with the HUD's text off too, and a ring
  where the prim will land. A refusal is in another color.
- **A viewport with no stage** opens the file (§8.2).

Not built, or not as planned:

- **`ToolContext::pickPoint`** (§3.2): the window has the hit point itself
  (`pickSurface()`), and no tool needs it yet.
- **Remote URLs** (§6): only local files are taken.
- **A pick while dragging** hasn't run in a test: there's no Hydra offscreen, so every
  tested drop lands on the ground plane.
- **A real drag from the file manager** hasn't been tried on any of the three systems.

### 8.2 What phases 3 and 4 have

**The drop menu** (§5; `tests/file_drop_test.cpp`, `tests/outliner_drag_test.cpp`). With
⌥ / Alt held the hover's note is "Choose what to do with "chair.usd" → /World/Chair", and the
drop opens the menu where the files were let go. `file_drop::choices()` is the menu as data,
`choose()` does an entry, `populateMenu()` and `showMenu()` are the popup.

- **The prim dropped on** is the Outliner's row, or in a viewport the prim under the cursor.
  Between rows and on the empty space there is none, and the "to Chair" pair isn't offered.
- **The first entries name where the new prim goes:** "as child" under the row, "under World"
  in a viewport, where the parent is the default prim and not the prim under the cursor, and
  "at the root".
- **Other formats** get "Import" and "Reference live". Whichever Settings > Import makes the
  plain drop is the bold one. "Import" converts even where the setting is to reference, and
  is disabled in a stage that isn't saved, which has no folder to convert into.
- **USD files and other formats together** get "Reference or import" and "Payload" for the
  children, and no "Add as sublayer".
- **"Add reference to Chair"** takes any file a plugin reads, as the Composition section's +
  does: another format is referenced as it is, and not opened to look for its prims.
- **"Add as sublayer"** is the root layer's strongest sublayer, as the Layer Editor's + adds
  one. Several files keep their order. A file in the layer stack already disables the entry.
- **A clashing type** (§5.1) is told from the prim's strongest opinion on its type. One of
  the stage's own layers beats any arc, and the tooltip says the prim stays what it is.
  Where the type comes from another arc the tooltip says only that the stronger arc decides,
  as the new arc's strength against it isn't worked out.
- **Several files onto one prim** are one undo step, "Add 3 References to Chair". The entry
  carries no "(as /First)" and no ⚠ then: the notification names each file that was added
  by its first prim.

**The Attribute Editor** (`tests/file_drop_targets_test.cpp`). The Composition section takes
files anywhere on it: a reference on the prim shown, a payload with Shift, through
`file_drop::addArcs()`. A file field takes one file and writes its path as Browse does,
relative to the layer where it can be, on the reference's and the payload's file too. Two
files, or a field that can't be edited, are refused with the reason as a tooltip.

**The Layer Editor.** The tree is `DragDrop` now, and its own rows still only move. Files
become sublayers through `LayerEditorViewPanel::addLayerFiles()`:

| Dropped | Where the sublayer goes |
|---|---|
| On a layer | Its strongest sublayer |
| Above or below a sublayer | That position in its parent |
| On the empty space | The root layer's weakest |
| Above or below the root or the session layer | Refused: there's no list they're in |

Each file is its own undo step, "Add anim.usda", as from the + menu. A file that can't be a
sublayer (in the stack already, not a layer) is named in a notification, and the others go
in.

**Opening.** There's no tab bar to drop on: stages switch through the Stages menu. A
viewport with no stage opens the file, with "Open "chair.usd" as a stage" beside the cursor,
and so does the main window wherever no panel takes the drop. Both go through
`openStageFile()`, so a file that is open already comes forward.

`file_drop::acceptFiles()` is what the section, the field and the window share: an event
filter that answers a drag of files as a copy, shows a refusal as a tooltip, and leaves any
other drag to the widget.

Not checked:

- **The main window's drop** has no test: the tests build panels, not the application.
- **The menu's place on screen** and a second drop while it's open.

## 9. Open questions

1. **Drops onto a viewport of another stage** than the current one: that viewport's stage is the
   target, and it becomes the current stage ([CURRENT_STAGE.md](CURRENT_STAGE.md)). Recommended.
2. **Dragging out:** an Outliner row or a Dependencies row dragged into Finder, as a file. Later.
3. **Dropping between usdcc windows or stages:** a prim dragged from one stage's Outliner into
   another's. Planned in [CROSS_STAGE.md](../in-progress/CROSS_STAGE.md): a plain drop copies, and the drop menu
   of §5 offers the reference.
4. **Scripts:** a `.py` onto the Script Editor opens it, or runs it with ⌥? Later, with the
   Script Editor's own owners.
