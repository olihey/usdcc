# Dropping Files into usdcc (plan)

Drag a file from Finder or Explorer onto a viewport, the Outliner, the Attribute Editor, the
Layer Editor or the tab bar. What happens depends on where it lands, never on a dialog. A USD file
gets a reference. Any other format goes through the import in [MESH_IMPORT.md](../in-progress/MESH_IMPORT.md)
first.

**Status:** planned 2026-11-29. Nothing is built. "Checked" below means read in this repository;
everything else is an assumption until it's tried.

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
| An Outliner row | A new **child** of that prim |
| Between two Outliner rows | A new prim at that position, as a sibling |
| The Outliner's empty space | A new prim at the root of the stage |
| The Composition section of the Attribute Editor | Adds the arc **to the prim being shown**, no new prim |
| An asset field (a texture, a reference's file) | Sets that path |
| The Layer Editor | Adds the file as a **sublayer**, at the drop indicator's position |
| The tab bar, or a viewport with no stage | **Opens** the file as a stage, as File > Open Stage does |

The rows that make a new prim follow the Outliner's drag-to-move rules
([OUTLINER_REPARENT.md](../done/OUTLINER_REPARENT.md) §1): onto a row, between rows, onto the empty space.
Composition (adding to an existing prim) has its own target in the Attribute Editor, where the
prim's arcs are already listed ([COMPOSITION_ARCS.md](../in-progress/COMPOSITION_ARCS.md) §4). From the Outliner
it's the ⌥ menu's "Add reference to <prim>".

Files that aren't stages or meshes have their own meaning:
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

In variant edit mode the Create menu's rule applies ([CREATE_MENU.md](../done/CREATE_MENU.md) §3): the
default prim if it's inside the variant being edited, otherwise the variant's prim.

### 3.2 The position

- **The surface under the cursor:** a pick at the drop point. `ToolContext::pickPrim` returns only
  a path today (`tool.h:128`), so this adds `pickPoint`, the world-space hit point from the same
  `TestIntersection()` (`hydra_viewport_window.cpp:1388`). The new prim sits on that point.
- **A miss:** the ground plane through the origin, for the stage's `upAxis`.
- **Looking at the horizon,** with no hit on the ground plane either: the origin.
- The position is a `xformOp:translate` on the new prim, in its parent's space. It's authored
  before the import's units/axis correction op ([MESH_IMPORT.md](../in-progress/MESH_IMPORT.md) §5), so moving
  the prim later doesn't fight the correction.
- **Several files at once** land at the same point, each one stepped by the previous one's
  extent along the view's right axis, so they don't overlap.

### 3.3 The overlay

While a drag is over the viewport, the HUD ([VIEWPORT_HUD.md](../done/VIEWPORT_HUD.md)) shows a small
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
`HydraViewportWindow::event()` handles them and passes them to the panel. *To check in phase 1*
on all three systems that the native window gets drags at all, before anything is built on it.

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
  ([COMPOSITION_ARCS.md](../in-progress/COMPOSITION_ARCS.md) §9).
- **A non-USD file** follows the import's default mode (convert or live,
  [MESH_IMPORT.md](../in-progress/MESH_IMPORT.md) §3). Shift makes its arc a payload either way.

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
- **The edit target** gets the arc, through `prim_actions::addArc()` (`prim_actions.cpp:1169`),
  at the front of the prepend list, as the Composition section's + does.

## 6. Accepting a drop

- **What's accepted:** `QMimeData::hasUrls()` with local files. A remote URL (`http`, `s3`) is
  accepted when one of the asset sources ([ASSET_SOURCES.md](../in-progress/ASSET_SOURCES.md)) handles it.
- **The action:** `event->setDropAction(Qt::CopyAction)` and `accept()`, whatever the source
  offered. A `MoveAction` from Explorer would delete the dragged file.
- **The path:** written relative to the edit target's layer when that layer is saved and the file
  is on the same volume, as the Composition section's + does. Otherwise absolute.
- **The Outliner** uses `InternalMove` today (`outliner_view_panel.cpp:101`), so external drops
  are refused. It moves to `DragDrop`, and its `dropEvent` tells its own rows (a move,
  [OUTLINER_REPARENT.md](../done/OUTLINER_REPARENT.md)) from files (this plan). Its existing drop note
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
| **2. Other formats** | Non-USD files through `importAsset()` ([MESH_IMPORT.md](../in-progress/MESH_IMPORT.md) phase 2), with the settings' defaults | A `.glb` dropped onto a row converts and references |
| **3. The drop menu** | §5 with §5.1's checks | Each entry; the missing defaultPrim and the clashing type |
| **4. The other targets** | The Attribute Editor's Composition section and asset fields, the Layer Editor, the tab bar | A sublayer at the indicator's position; an asset field set; a stage opened |

## 9. Open questions

1. **Drops onto a viewport of another stage** than the current one: that viewport's stage is the
   target, and it becomes the current stage ([CURRENT_STAGE.md](../done/CURRENT_STAGE.md)). Recommended.
2. **Dragging out:** an Outliner row or a Dependencies row dragged into Finder, as a file. Later.
3. **Dropping between usdcc windows or stages:** a prim dragged from one stage's Outliner into
   another's. Planned in [CROSS_STAGE.md](../in-progress/CROSS_STAGE.md): a plain drop copies, and the drop menu
   of §5 offers the reference.
4. **Scripts:** a `.py` onto the Script Editor opens it, or runs it with ⌥? Later, with the
   Script Editor's own owners.
