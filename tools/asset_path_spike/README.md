# Spike: `replace_path` (docs/ASSET_PATH_ACTIONS.md phase 1)

Rewriting an asset path where it is written, for the three places the plan names: an asset
attribute's value, a reference's or payload's entry, a sublayer's entry. Python on
`usd-core` (checked with 26.11), no Qt, so it runs without building usdcc:

```
pip install usd-core
cd tools/asset_path_spike && python -m unittest test_replace_path -v
```

24 cases, all passing (2026-12-11). The C++ would sit beside `prim_actions::changeArc()`
and `layer_actions::setSublayerOffset()`.

## A site

```python
Site(kind, layer, spec, asset_path,   # attribute | reference | payload | sublayer
     time, element,                   # attribute: default or a sample; an asset[] element
     part, index,                     # list op part and position; a sublayer's index
     scope)                           # "local": the stage's layer stack; "arc": inside a referenced file
```

Addressed by position, with the text seen when the menu was built: a site that changed
since is refused, never written over.

## Findings

1. **All three rewrite cleanly at one site.** A default, one sample, one array element, a
   value inside a variant; a reference keeps its prim path, offset, custom data and place;
   a sublayer keeps its offset. Writing the old text back gives a byte-identical layer, and
   no other layer changes. The site's layer is often not the edit target, so the undo step
   is `UndoManager::apply(stage, layer, ...)`, as `setSublayerOffset()` does.
2. **Match by position, not by value.** `changeArc()` uses `ReplaceItemEdits()`, which
   rewrites every equal entry in every part, deletes included, and two entries naming the
   same file are told apart only by prim path and offset. Setting the one part avoids both.
3. **A `delete` entry is a site of its own.** Re-pinning `prepend` leaves a `delete` of the
   same file on the old path, which then deletes nothing. Whether a pin change rewrites
   both is a decision for the plan.
4. **A site inside a referenced file can't be rewritten.** It would edit the library's
   file. For an attribute an override in the edit target works; for a nested reference
   nothing does: a delete + prepend on the shot's prim adds the new file, and the old one
   stays composed (tested). So nested arcs get commands, not `replace_path`, which matters
   for "pin the whole stage" and the Outliner question (§10 #3, #5).
5. **A replaced sublayer is dropped from memory** once no path names it: its unsaved edits
   go and, if it was the edit target, the target is dead. Refused here when the old layer
   is the edit target or dirty; the undo step must also keep the old layer (`apply()`'s
   `keep`), or undo reopens it from disk.
6. **While a stage is shared, only the live layer is synced** (SHARED_STAGE.md §2), so
   "Peers sends it as any edit" (§4.2) is wrong for a write into the site's own layer.
   `override_path()` writes into the live layer instead:
   - an attribute: the value with the one path changed; for a sample, every sample is
     copied, since one sample in a stronger layer hides all those below;
   - a reference or payload: delete the old, prepend the new. It composes, but the arc
     moves to the front of the list, so its strength changes;
   - a sublayer: no override exists, refused.
   A relative path has to be re-anchored to the live layer. That's done for files; for
   a URI scheme it needs the resolver.
7. **`@` in a path** (`Crate@12/`) is written between `@@@` in `.usda`. Sdf does that and
   reads it back, but a hand-written `@Crate@12/x.usd@` doesn't parse (the fixtures hit it).
   Worth a line in ASSET_SERVER.md's naming.

## Not covered

- Asset paths in dictionaries: value clips' `assetPaths`, `assetInfo`, custom data.
- The real UndoManager recorder and Peers' ops (the spike compares layer text instead).
- A layer the Layer Editor knows by identifier (muted, expanded) after its path changes.
