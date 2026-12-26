# Working Across Stages (plan)

With two stages open, take prims from one into the other: as a copy, as a reference or payload to
the prim in the other stage's file, or as a move. By the clipboard, by dragging between Outliners,
onto a viewport or onto the Attribute Editor, and from scripts.

This page plans what is particular to two stages. The copy itself and its fix-ups are
[COPY_AND_FLATTEN.md](COPY_AND_FLATTEN.md) §3, and where a drop goes and what its modifiers mean
follow [FILE_DROP.md](../done/FILE_DROP.md) §2 to §5.

**Status:** planned 2026-12-18 ([#314](https://github.com/olihey/usdcc/issues/314)). Built:
phase 1, the copy with its fix-ups and Copy, Cut, Paste and Duplicate on it (§11.1), and
phase 2, the clipboard between two stages with a Cut pasted elsewhere told as a move (§11.2).
Nothing else is built. "Checked" below means read in this repository; everything else is an
assumption until it's tried.

## 1. Decisions

Taken 2026-12-18:

- **A plain drag of prims from another stage copies them.** ⌥ / Alt opens the drop menu (§6.3)
  with everything else: reference, payload, add to the prim under the cursor, move. A copy always
  works, from an unsaved stage too, and never makes the target need the source's file unasked. A
  plain *file* drop still adds a reference ([FILE_DROP.md](../done/FILE_DROP.md) §1): a file can only be
  referenced or imported, a prim of an open stage can also be copied.
- **A copy keeps the source's references,** payloads and variant sets, with the source's
  overrides on them (§4.1). It is flattened only when that is asked for: Copy Flattened in the
  drop menu, Paste Flattened in Paste Special.
- **Ctrl+Shift, or ⌥⌘ on macOS, held at the drop references,** without the menu (§6.2). They
  are the keys of the system's own link drag, but usdcc reads the keys itself, on every system,
  and ignores the action the drop carries. Shift alone stays the payload of a file drop.
- **Cut in one stage and Paste in another is allowed,** as two undo steps, one on each stage's
  stack. The notification says so: "Moved Chair to shot_020.usda", with "Undo in each stage:
  the paste here, the cut in set.usda." under it.
- **A reference to a source that isn't saved shows a warning to save it first** (§5.2). It is the
  one dialog a drop can raise, and only when the reference can't be made as asked. The same for
  a source with unsaved changes: the reference isn't made until they're saved.
- **Where a prim from another stage lands is an option** (§8.1): where it stood in the source,
  with its own transform, or at its new parent's origin. A setting has the default, where it
  stood, and the drop menu and Paste Special change it for one drop or paste.
- **Between two usdcc processes only the clipboard works.** A drag from another usdcc is refused,
  with a note that says to copy and paste (§3).

Following from the pages this builds on:

- **One copy operation.** Everything here that copies calls `copyPrims()`
  ([COPY_AND_FLATTEN.md](COPY_AND_FLATTEN.md) §3.2) with a snapshot of the source (§3.1 there).
- **Only the target changes,** as one undo step in its edit target. The source is edited only by
  a move (Cut, §4) and by Extract to Stage (§7.2).
- **The row or point under the cursor decides where it goes,** never the selection.
- **What will happen is said before the drop:** the Outliner's drop note, the viewport's overlay.

## 2. What there is

*Checked:*

- **Several stages at once.** Each view panel shows a stage of its own choice, each stage has its
  own selection (`StageManager::selectedPaths()`) and its own undo stack
  (`UndoManager::stack()`), and the current stage follows the focused panel
  ([CURRENT_STAGE.md](../done/CURRENT_STAGE.md)).
- **A drag between two Outliners is refused.** The tree is `InternalMove`
  (`outliner_view_panel.cpp:186`), which takes drops only from itself, and
  `UsdPrimTreeModel::canDropMimeData()` accepts only `Qt::MoveAction`. Since
  [FILE_DROP.md](../done/FILE_DROP.md) phase 1 the tree is `DragDrop`, for files, and it is the model
  that refuses rows of another stage, with a note to copy and paste.
- **The drag doesn't say which stage it is from.** `UsdPrimTreeModel::mimeData()` writes prim
  paths, one a line, as `application/x-usdcc-prim-paths`. Taken by another stage's tree as it is,
  it would move that stage's own prims of the same paths. Since then it says: §3's fields are
  written beside the paths (`prim_clipboard::originFor()`), which is what the model refuses by.
- **The viewport takes no drags.** `HydraViewportWindow::event()` handles no drag or drop event.
  Since [FILE_DROP.md](../done/FILE_DROP.md) phase 1 it takes files, through a handler its panel sets.
- **Prims as text.** `share::primsAsUsda()` and `share::pasteUsda()` (`share/prim_text.cpp`), for
  Send To > Selected Prims. The first flattens the whole stage and copies the prims out with
  `SdfCopySpec`; the second pastes at the same paths, the next free name on a clash. Neither
  remaps a path or an asset path.
- **Adding an arc.** `prim_actions::addArc()` adds a reference or payload, with an asset path and
  a target prim, as one undo step. The Composition section's + calls it (`property_sheet.cpp`).
- **A new prim with a reference.** `mesh_import::author()` makes an Xform with the arc and, when
  the units or the up axis differ, `xformOp:transform:importCorrection`.
  `mesh_import::assetPathFor()` names a file relative to a layer where it can.
- **A prim of a file.** `pickPrimFromFile()` asks for one, and Show Prims (`PrimTreeDialog`) shows
  a file's prims without opening it as a stage ([SHOW_PRIMS.md](../done/SHOW_PRIMS.md)).
- **Edits across stages.** `UndoManager::beginGlobalEdit()` opens a session on every open stage,
  and `applyAcrossLayers()` records layers of other open stages in one step.
- **Unsaved layers.** `layer_actions::unsavedLayers()` lists a stage's. Save Stage As
  (`saveStageAsAndSwitch()`) closes the stage and opens the written file in its place, so the
  `StageRefPtr` changes, and the undo history doesn't come along.
- **The Material Editor's clipboard** is text (`shade_actions::copyToText()`,
  `pasteFromText()`, under `application/x-usdcc-shade-nodes`), and a connection to something
  outside the pasted Material is dropped.
- **Stage Diff** ([STAGE_DIFF.md](STAGE_DIFF.md)) compares two open stages and selects a changed
  prim in either. It changes nothing.
- **Python** has `usdcc.usd.import_asset()` and no call that copies or references a prim.

*Not checked:* that an edit to the source's layer shows at once in a stage referencing it
(§5.1), whether the Material Editor's paste works into another stage as it is, and everything
[COPY_AND_FLATTEN.md](COPY_AND_FLATTEN.md) §2 lists as not checked.

## 3. Saying where a drag is from

The drag's data gains its source, in a new format beside the paths:

| Field | For |
|---|---|
| The process id | Telling this usdcc from another one running, whose drag is refused |
| The stage's `cacheId()` | `StageManager::findByCacheId()` finds the source stage in this process |
| The root layer's identifier, and whether it's a saved file | Paste as Reference from another process's clipboard; the warning of §5.2 |
| The prim paths | As now |

- **The same stage:** a move, as today ([OUTLINER_REPARENT.md](../done/OUTLINER_REPARENT.md)).
- **Another stage of this process:** the drop takes what it needs from the source stage itself.
- **Another usdcc process:** refused, the drop note saying "Copy and paste to bring prims from
  another usdcc". Without the process id its paths would be taken for the target's own.
- **The tree** moves to `DragDrop`, as [FILE_DROP.md](../done/FILE_DROP.md) §6 needs too, and the model
  accepts every action beside the move. What a drag from another stage does is decided by the
  keys held (§6.2), never by the action, and the drop is accepted as a copy.

The clipboard carries the same fields with the snapshot as `application/x-usdcc-usda`
([COPY_AND_FLATTEN.md](COPY_AND_FLATTEN.md) §3.1). So another usdcc process can paste what was
copied, and Paste Special (§6.1) can offer a reference there when the source is a saved file.

## 4. What a transfer can make

| Action | What the target gets | The source must be |
|---|---|---|
| **Copy** | What the source's own layers say of the prims: the same references, payloads and variant sets, with its overrides (§4.1) | Anything, unsaved too |
| **Copy Flattened** | The prims as shown, needing no other file but textures. Only when asked for | Anything, unsaved too |
| **Reference**, **Payload** | A new prim with an arc to the source's file and prim (§5) | A saved file |
| **Add reference to a prim** | The arc on the prim under the cursor, no new prim | A saved file |
| **Move** | A copy, and the prims deleted in the source (`prim_actions::deletePrims()`) | Editable |
| **Overrides only** | The source's local opinions as `over`s, on a prim that brings in the same asset (§7.3) | Anything |
| **Extract to Stage** | The prims in the other stage's file, referenced back in the source (§7.2) | The other stage a saved file |
| **Sublayer** | A layer of the source's stack as a sublayer of the target's | A saved layer |
| **Material** | A Material copied or referenced, and bound (§7.4) | As Copy or Reference |

### 4.1 A copy keeps references

A plain copy is [COPY_AND_FLATTEN.md](COPY_AND_FLATTEN.md) §3.1's *as authored* form: the
source's root layer and its sublayers merged for those prims, the session layer left out.

- **A prim that is a reference there is the same reference here,** to the same file, with the
  overrides the source made on it. A set's worth of props stays a list of references, and the
  target never needs the source's file.
- **A prim that brings nothing in** is its own values and children, which is all there is to it.
- **What an arc inside the source points at** (a class it inherits, an internal reference's
  target) isn't among the copied prims: it comes along, as paths to prims not copied do
  ([COPY_AND_FLATTEN.md](COPY_AND_FLATTEN.md) §3.3).
- **A file the target can't resolve** (§5.4): the copy is refused, the note naming the file and
  Copy Flattened. Nothing is flattened unasked.
- **Copy Flattened** is the *as composed* form, for a copy that must need no other file: from
  the drop menu (§6.3), Paste Special (§6.1) and `copy_prims(flatten=True)` (§10).

## 5. A reference to a prim of another stage

A new prim under the drop's parent, named after the source prim, with
`references = @source.usda@</World/Chair>`. It has no type of its own, so the source's comes
through. The prim path is left out when the source prim is the file's default prim, and the asset
path is written by `mesh_import::assetPathFor()`.

### 5.1 What it shows

- **What the source's file says at that path:** its root layer with its sublayers, and what the
  prim's ancestors bring in there. Not the source's session layer, its load rules, or a variant
  selection that was never saved. The drop note says "as saved in set.usda" for that reason.
- **Live, in this session:** both stages hold the same layer in memory, so an edit in the source
  stage should show in the target at once, before either is saved. *To check first in phase 3.*
- **Its place:** a reference keeps the prim's own transform, not its parents'. §8.1 says what
  the drop adds for that.
- **Frame rates:** USD scales a referenced layer's time by the two `timeCodesPerSecond`. A copy's
  time samples need the same scaling, as a fix-up of its own (§8).

### 5.2 A source that isn't saved

- **Never saved** (an anonymous root layer): a warning, "Save <stage> before referencing it.",
  with **Save As...** and **Cancel**. Save As runs `saveStageAsAndSwitch()`, and the drop then
  goes on with the stage that returns, as the first one has closed.
- **Saved, with unsaved changes** in a layer the prim uses: a warning, "<stage> has unsaved
  changes. Save it before referencing it.", with **Save and Reference** and **Cancel**. There
  is no way to reference it as it is: the file would lack what the target shows.
- **Cancel** does nothing. **Copy** is not offered there: the drop menu has it.
- The menu's entries say it beforehand: "Reference as child (save set first)".

### 5.3 A source prim that is itself a reference

Referencing `shot_010.usda</World/Chair>`, where the chair comes from `chair.usd`, makes one shot
need the other. A plain copy doesn't: it gives the target the same arc to `chair.usd` and the
shot's overrides on it (§4.1). So for such a prim the drop note of a reference drag, and the
tooltip of the menu's reference entries, say so: "Chair is a reference to chair.usd in
shot_010.usda. A copy keeps that reference." The reference to the shot is still made when it's
asked for.

### 5.4 Where it's refused

Beside [FILE_DROP.md](../done/FILE_DROP.md) §7, in the drop note or the entry's tooltip:

- **A cycle:** the target's edit target layer is among the layers the source uses
  (`UsdStage::GetUsedLayers()`), so the source already depends on the target.
- **A path the target can't resolve:** the two stages can have different asset environments
  ([REMOTE_ASSETS.md](REMOTE_ASSETS.md)). The asset path is resolved in the target's before the
  arc is added.
- **The same stage:** a link there is an internal reference (§6.4), not this.

## 6. The gestures

### 6.1 The clipboard

Edit > Copy, Cut and Paste, and the Outliner's menu, as
[COPY_AND_FLATTEN.md](COPY_AND_FLATTEN.md) §4 plans them. Paste goes under the one selected prim,
else the default prim, of the stage in the focused panel. Paste keeps references, as a plain drop
does (§4.1). **Edit > Paste Special** adds:

| Entry | Does |
|---|---|
| Paste Flattened | Copy Flattened (§4) |
| Paste as Reference, as Payload | §5, to what was copied |
| Paste Overrides | §7.3, onto the selected prim |
| Place ▸ | §8.1's three, the setting's one checked: the next entry chosen pastes that way |

### 6.2 Dragging prims

| Dropped onto | A plain drop | The menu's "to <prim>" entries |
|---|---|---|
| An Outliner row of another stage | A copy as a child of that prim | Add the arc to that prim |
| Between two rows, or the empty space | A copy at that position, or at the root | none |
| A viewport of another stage | A copy under the default prim, at the point under the cursor ([FILE_DROP.md](../done/FILE_DROP.md) §3) | The prim under the cursor |
| The Attribute Editor's Composition section | A reference on the prim being shown, to the dragged prim | none |
| A relationship's row, a material binding | For a Material: §7.4 | none |
| A stage's tab, or a viewport with no stage | Refused, with a note (later: §7.2's New Stage from Selection) | none |

What is held at the drop:

| Held | Result |
|---|---|
| Nothing | Copy |
| **Ctrl+Shift**, **⌥⌘** on macOS | Reference (§5), with its warning when the source isn't saved |
| **⌥ / Alt** | The drop menu (§6.3), which also has the payload |

- **The keys are read at the drop** (`QDropEvent::modifiers()`), and on each drag-move for the
  note, as [FILE_DROP.md](../done/FILE_DROP.md) §4 reads its own and as the reparent's Alt is read
  today. The same code on all three systems, with nothing to find out about how each reports a
  link drag: Wayland's drag protocol, for one, has copy, move and ask, and no link.
- **The action the drop carries is ignored.** Every drag here starts in usdcc itself, as one
  from another process is refused (§3), so no other program's meaning for it is lost.
- **Exactly those keys:** Ctrl+Shift is `Qt::ControlModifier | Qt::ShiftModifier`, and ⌥⌘ on
  macOS is `Qt::AltModifier | Qt::ControlModifier`, as Qt calls ⌘ Control there. ⌥ alone is the
  menu, so the two are told apart by comparing all the keys held, not by testing for one.
- **The cursor** may show the system's copy badge while a reference is made, as the system
  doesn't know. The drop note says "Reference".
- **Onto the Composition section** a plain drop already adds a reference, so the keys change
  nothing there.

The drop note and the viewport's overlay say what the drop will do:

```
Copy "Chair" from set.usda → /World/Props, where it stood
Copy 3 prims from kit.usda → /World/Props, at the origin  (2 materials they use come along)
Reference "Chair" as saved in set.usda → /World/Props, where it stood   (Ctrl+Shift held)
Can't drop here: set.usda already uses shot_020.usda
```

After a drop the target's stage is current, and the new prims are selected in it.

### 6.3 The drop menu (⌥ / Alt)

The same popup as a file's ([FILE_DROP.md](../done/FILE_DROP.md) §5), with a prim's entries:

```
Drop "Chair" from set.usda on /World/Props
  ▸ Copy as child
    Copy flattened as child
    ─────────
    Reference as child
    Payload as child
    Add reference to Props
    Add payload to Props
    ─────────
    Move here
    ─────────
    ● Where it stood
    ○ With its own transform
    ○ At the parent's origin
```

- **"Copy flattened"** is the only way a drop flattens (§4.1), and "to Props" shows only for a
  drop onto a prim.
- **The last three** are §8.1's placements, the setting's one checked. Choosing one leaves the
  menu open and changes this drop only, not the setting. They're left out in a viewport, where
  the point under the cursor is the place, and disabled for "to Props", which makes no new prim.
- **An entry that can't apply** is disabled, with why as its tooltip.

### 6.4 Inside one stage

A plain drag moves, as now, and **Alt keeps the local transform**, as it's built
([OUTLINER_REPARENT.md](../done/OUTLINER_REPARENT.md) §1). So there's no drop menu inside one stage: Alt
is taken. Ctrl+Shift (⌥⌘) makes an **internal reference** to the dragged prim, under the row it's
dropped on, and a copy is Duplicate ([COPY_AND_FLATTEN.md](COPY_AND_FLATTEN.md) §4). On macOS ⌥⌘
is told from ⌥ alone as in §6.2.

### 6.5 Other things to drag from

- **Show Prims:** a row of the dialog, for a prim of a file that isn't open. Reference and
  payload only, as the dialog's stage is a look at a file.
- **A row of the Dependencies panel:** as dropping that file ([FILE_DROP.md](../done/FILE_DROP.md)).
- **A layer of the Layer Editor,** onto another stage's Layer Editor: added as a sublayer at the
  drop indicator.
- **A change in Stage Diff:** §7.5.

## 7. Workflows

### 7.1 What the gestures above already give

1. **Dressing a set from a kit:** the kit's stage beside the shot's, props dragged in with the
   menu's Reference, each at the point under the cursor.
2. **Kitbashing:** pieces of an old shot copied out, needing nothing of it afterwards.
3. **Shot to shot:** a light rig or a camera copied across, or moved with Cut and Paste.
4. **Editing in context:** Open as Stage on a reference ([COMPOSITION_ARCS.md](../done/COMPOSITION_ARCS.md)
   §3) opens the asset beside the shot, and its edits show in the shot (§5.1).

### 7.2 Extract to Stage

The selected prims go to another open stage, or a new one, and are referenced back at the same
paths: [COPY_AND_FLATTEN.md](COPY_AND_FLATTEN.md) §5.2's Extract to File with an open stage as
the file. A prop built in a shot becomes an asset this way. Two undo steps, as a move.
**New Stage from Selection** is the same into a new stage, with or without the reference back.

### 7.3 Overrides only

The source's local opinions on a prim and what's under it, written as `over`s onto a prim of the
target that brings in the same asset. The paths under the two prims match, as both come from one
file.

- **Shot to shot:** the tweaks made to a chair in one shot, onto the chair in the next.
- **Push to the asset:** from the shot's prim onto the asset's own stage (§7.1 #4), then removed
  in the shot: a move, as two undo steps.

An opinion on a path the target's prim doesn't have is listed and left out.

### 7.4 Materials

A Material dragged onto a prim of another stage, in the Outliner or the viewport: copied into the
target (under the default prim's `Looks`, made if needed) and bound to that prim, as one undo
step. The menu offers a reference instead. A Material of that name and the same content already
there is bound, not copied again.

### 7.5 Taking a change from Stage Diff

A row's menu gains **Copy to A** and **Copy to B**: an added prim is copied (§4), a changed value
is set in the other stage's edit target, a removed prim is deleted or deactivated. One undo step
on the stage that changes. The diff then says it is out of date, as it does today.

## 8. What a copy between stages must put right

[COPY_AND_FLATTEN.md](COPY_AND_FLATTEN.md) §3.3 has asset paths, paths inside the copy, paths to
prims not copied, time offsets, and units and up axis. Two stages add:

| Fix-up | What | Why |
|---|---|---|
| **The session layer** | Left out of every copy, a flattened one too | A prim hidden only in the source's viewport would arrive invisible |
| **Frame rate** | Time samples scaled by the two stages' `timeCodesPerSecond` | 24 frames of a 24 fps source are 30 in a 30 fps shot |
| **Place** | One of three placements for each copied or referenced root (§8.1) | A prop out of a set should stand where it stood; one out of a kit shouldn't |
| **Asset environment** | Asset paths resolved in the source's environment, written so the target's finds them, else absolute | The two stages can resolve the same path differently |
| **Variant edit mode** | The target's edit target maps the paths, as `pasteUsda()` does | A paste while editing a variant goes into the variant |

### 8.1 Where a prim lands

Which is right depends on the source, so it's an option with three values:

| Placement | The new prim | For |
|---|---|---|
| **Where it stood** (the default) | Has the world transform it had in the source | A prop out of a set, a light rig from another shot |
| **With its own transform** | Keeps its own transform; its parents' are left behind | A prim whose parents don't matter |
| **At the parent's origin** | Keeps its rotation and scale, its translation cleared | A kit laid out in a grid, where a prop's own transform is only its slot |

- **The setting** `Outliner/placeFromOtherStage` (`world`, `local`, `origin`) has the default.
  The drop menu (§6.3) and Paste Special's Place (§6.1) change it for one drop or paste, and the
  drop note says which applies.
- **A copy** gets it in its own transform, as a reparent does
  (`XformStack::setLocalTransform()`, [OUTLINER_REPARENT.md](../done/OUTLINER_REPARENT.md) §3.6): the op
  stack becomes translate, rotate and scale, and nothing is written when the transform wouldn't
  change.
- **A reference** keeps its ops, which are the file's. The difference goes into one op ahead of
  them on the new prim, `xformOp:transform:placement`, as import's correction does. The new prim
  then authors the op order, so an op the source adds later doesn't come through until the order
  is cleared. *To check* that this reads well in the Attribute Editor's transform section.
- **Animated** parents, or an animated prim for the origin: placed for the frame shown, with the
  op ahead for a copy too, and logged, as a reparent does.
- **Several prims** at the origin keep their places relative to the first one, so they don't
  land on each other.
- **Units and up axis** are corrected whichever is chosen
  ([COPY_AND_FLATTEN.md](COPY_AND_FLATTEN.md) §3.2).
- **A viewport drop** puts the prims at the point under the cursor: the origin placement, moved
  there.

## 9. Undo, selection and sharing

- **The target** gets one undo step, named for what came in ("Paste Chair", "Reference Chair
  from set.usda"), with the new selection in it (`UndoManager::SelectionScope`).
- **A move** is that and a "Cut Chair" step on the source's stack. Undoing one leaves the other:
  the notification says so, and names both stages.
- **A big copy** runs off the UI thread behind the panel's busy state
  ([PANEL_BUSY.md](../done/PANEL_BUSY.md)); the snapshot is made on a masked stage, so a prop out of a
  big set stays quick.
- **A shared stage** ([SHARED_STAGE.md](../done/SHARED_STAGE.md)): the edit reaches the others as any
  edit does. A reference to a file they don't have is §13.7 there.

## 10. Scripting

In `usdcc.usd`, each one undo step, with the options the menus have:

```python
copy_prims(paths, source=None, target=None, parent=None, flatten=False, place=None) -> list[Sdf.Path]
reference_prim(path, source=None, target=None, parent=None, payload=False, place=None) -> Sdf.Path
move_prims(paths, source=None, target=None, parent=None, place=None) -> list[Sdf.Path]
```

`place` is `"world"`, `"local"` or `"origin"` (§8.1); `None` is the setting.

`source` and `target` default to the current stage, so the same calls duplicate and make internal
references inside one stage. `reference_prim()` raises for a source that was never saved or
has unsaved changes: a script gets no dialog, and saves first. [MCP.md](../planned/MCP.md) offers the same
three.

## 11. Phases

Phases 1 and 2 are [COPY_AND_FLATTEN.md](COPY_AND_FLATTEN.md)'s own; they come first.

| Phase | Work | Tests |
|---|---|---|
| **1. The copy and its fix-ups** | [COPY_AND_FLATTEN.md](COPY_AND_FLATTEN.md) phases 1 and 2, with §8's session layer, frame rate and the three placements of §8.1 | A hidden-in-session prim arrives visible; a 24 fps animation in a 30 fps stage; a prop under a moved parent lands where it stood, with its own transform, and at the origin; a referenced prop copied is the same reference with its overrides, and its geometry only with `flatten` |
| **2. The clipboard between stages** | Copy and Paste across two stages; Cut as two steps with its notification | Paste after the source closed; Cut and Paste, then Undo in each stage |
| **3. Dragging between Outliners** | §3's drag data, the tree in `DragDrop`, the plain copy and its drop note; §5.1's live check | A drag onto a row, between rows, the empty space; a drag inside one stage still moves; another stage's paths never move the target's own prims; data with another process id is refused |
| **4. Reference, its keys and the menu** | §6.2's keys; §5 with its warning and refusals; §6.3 with its placements, and §8.1's op for a reference; Paste Special | A drop with Ctrl+Shift held references and a plain one copies, whatever action it carries; ⌥⌘ on macOS references and ⌥ alone opens the menu; a reference where it stood gets the placement op, and none when its parents don't move it; an anonymous source asks to save and goes on with the saved stage; one with unsaved changes offers only Save and Reference; a cycle is refused; a default prim gets no prim path; a relative asset path |
| **5. The viewport and the Attribute Editor** | With [FILE_DROP.md](../done/FILE_DROP.md) phase 1's drag events and pick point; the Composition section's drop | A drop at a hit and at a miss; an arc added to the shown prim |
| **6. Scripting** | §10, and MCP when it's there | The three calls between two stages and inside one, with each `place` |
| **7. Extract, overrides, materials** | §7.2 to §7.4 | Extracted prims come back at the same paths; overrides land on the same asset and skip a missing path; a Material is bound and not copied twice |
| **8. Stage Diff, Show Prims, layers** | §7.5 and §6.5 | Copy to B makes the row disappear on the next compare |

The tests go through `canDropMimeData()` and `dropMimeData()`, as
[OUTLINER_REPARENT.md](../done/OUTLINER_REPARENT.md) §4's do: Qt's drag runs a loop of its own. The keys
are an argument of what the drop calls, so a test gives them without pressing any.

### 11.1 What phase 1 has

`usdcc/usd/prim_copy.h` (in `usdcc_usd_ui`, tests in `tests/prim_copy_test.cpp`) has the two
calls everything else is built on:

```cpp
Snapshot copySnapshot(stage, paths, Form::Authored | Form::Flattened);
Copied   copyPrims(undo, stage, snapshot, parent, options);   // one undo step
std::string snapshotText(snapshot);   Snapshot snapshotFromText(text);
```

A snapshot is a layer of its own with everything a later copy needs, so the source can change or
close meanwhile, and its USDA text is the whole of it: what §3 puts on the clipboard.

What it does, as the plan says: the session layer left out of both forms; references, payloads
and variant sets kept as authored, and gone when flattened; names made free under the parent
(`Chair1`); paths between the copied prims following them; asset paths anchored to the layer
they were written in and written for the edit target's layer; time samples, splines and the
offsets of references scaled between the two frame rates; units and up axis corrected; the
three placements of §8.1, with the op ahead and a note for an animated prim or parent; the
edit target mapping the paths, and its time offset taken out of the samples; a reference the
target can't find refused.

What building it settled:

- **A prop inside a referenced set** has no arc of its own to keep. What reaches a prim through
  an arc *above* it is merged into the copy, with that arc's time offset, as nothing above comes
  along. An arc written on the prim or below it stays an arc.
- **What the arcs of a prim point at inside its stage** (a class it inherits, the target of an
  internal reference) comes along, beside the prims. So does a material they're bound to, unless
  `copyMaterials` is off.
- **A copy back into the stage it was taken from** leaves those where they are and points at
  them: a duplicate shares its prototype and its material.
- **A path to a prim that isn't copied** stays the source's path (`Outside::Keep`, the default)
  or is removed (`Outside::Clear`). The copy returns the ones it kept, for a note to list.
- **A reference the source itself can't find** is copied as it is. Only one the source finds and
  the target doesn't is refused.
- **Units and up axis** go into the prim's own transform with the placement, not into an op of
  their own as [COPY_AND_FLATTEN.md](COPY_AND_FLATTEN.md) §3.2 has it: one matrix instead of two
  ops. A prim with no transform of its own (a Scope) can't take either, and the copy says so.

Not exact yet: the frame-rate scaling of a reference's offset when the edit target's layer has
a `timeCodesPerSecond` of its own that differs from the stage's.

**The commands** are `usdcc/usd/prim_clipboard.h` (tests in `tests/prim_clipboard_test.cpp`):
Cut, Copy, Paste and Duplicate in the Edit menu, in the prim menu, and Paste in the menu of the
Outliner's empty space.

- **The clipboard** holds the snapshot's USDA text under `application/x-usdcc-usda` and as
  plain text. A USDA file copied as text in an editor pastes too. Copy and Paste therefore work
  between two stages, and after the source closed, without anything of phase 2.
- **Paste** goes under the one selected prim, else under the default prim, else to the root,
  where the prim stood (§8.1). It leaves the selection alone: a second paste lands beside the
  first, and the Outliner shows what came.
- **Cut** is a copy and then a delete as the Delete key does it, with its question, as one
  undo step named for the cut (§11.2).
- **Duplicate** (Ctrl+D) puts each prim beside itself, whatever their parents, as one step, and
  selects the copies. It doesn't use the clipboard.
- **The keys** are the Outliner tree's and the viewport's, as Delete's are, not the window's:
  the Dope Sheet, the Material Editor, the log and every text field use the same keys for their
  own content. The menus show them. In the Edit menu on macOS they show none, as a key shown in
  the menu bar there is a key of the whole window.

Left from [COPY_AND_FLATTEN.md](COPY_AND_FLATTEN.md) phase 2:

- **`primsAsUsda()` and `pasteUsda()`** (File > Send To) keep their own text. What they send
  puts a prim back under the same parent path on another machine, which may run an older usdcc;
  moving them onto the snapshot changes both.
- **Paste Flattened** comes with Paste Special in phase 4.

### 11.2 What phase 2 has

Copy and Paste between two stages came with phase 1's commands. Phase 2 adds what makes a Cut
pasted elsewhere a move, and what the clipboard says of its source:

- **The origin.** Beside the snapshot the clipboard holds §3's fields, as JSON under
  `application/x-usdcc-prim-origin` (`prim_clipboard::Origin`, read with `origin()`): the
  process id, the source stage's `cacheId()`, its root layer's identifier and whether that is a
  file, the paths of the top-most prims, whether they were cut, and an id that tells one copy
  from the next. Plain USDA text has none. Phase 3's drag carries the same fields, and phase
  4's Paste as Reference reads them.
- **Cut is one step, "Cut Chair"** or "Cut 3 Prims", on the source's stack.
  `prim_actions::deletePrims()` takes the step's text for that. The clipboard says the prims
  were cut only once they're gone: a cut whose delete is cancelled or refused leaves them as
  copied.
- **The first paste of cut prims into another stage is the move.** It is still a "Paste Chair"
  step there, and a toast says "Moved Chair to shot_020.usda", with "Undo in each stage: the
  paste here, the cut in set.usda." A second paste of the same clipboard is a copy and says
  nothing. So is a paste back into the stage they were cut from, whose own stack has both
  steps.
- **Another usdcc** pasting cut prims is told the same: the stage's number means a stage only
  in the usdcc that wrote it, so the process id is compared first. It also decides whether an
  unsaved source's name can mean the stage pasted into, which phase 1 took from who owns the
  clipboard.

Not built: a cut pasted into another stage isn't undone as one. That is §1's decision, and
§9's reason: the two stages have a stack each.

## 12. Open questions

None are left: §1 has what was decided. What is marked *to check* in §5.1 and §8.1 is found out
while building.

## 13. Not planned

- **A drag between two usdcc processes** (§3): the clipboard is the way.
- **Prims of several stages in one drag or one copy.** A drag starts in one tree, and the
  clipboard holds one copy: it takes one gesture per source stage.
- **Referencing a source as it is, with unsaved changes** (§5.2).
- **Flattening unasked** (§4.1), also where a reference can't be kept.
- **Following the system's link drag** (§6.2): the keys are read, the same on every system.
