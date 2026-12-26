# Copying and Pasting Attribute Values

Copy the value of an attribute in any editor and paste it onto another one. When both have the
same type the value is pasted as it is. When they don't, the paste offers a conversion: at once
where nothing is lost, as a choice where something is.

A row has more than a value: an attribute's animation, a shader input's connection and a
relationship's targets are copied and pasted too, each by its own menu entry (§7).

**Status:** planned and built on 2026-12-24: every phase of §9, with the tests of §8. §1 to §10
are the plan; §11 says what was built and where it differs. Not tried by hand: the menus on
screen, and a paste between two usdcc windows (the tests run offscreen, in one process).

## 1. Decisions

All taken on 2026-12-24, with what was not chosen beside each.

| # | Decision | Chosen | Instead |
|---|---|---|---|
| 1 | How a conversion that loses something is offered | A **Paste Converted** submenu, each entry showing the value it would give | A dialog that asks; converting without asking |
| 2 | Keyboard | None. The row's menu only | `Ctrl+Shift+C` and `Ctrl+Shift+V` on the row under the pointer |
| 3 | A relative asset path pasted into another layer | Rewritten relative to the edit target | Pasted as written |
| 4 | Colors of two color spaces | A submenu offers the color converted and the numbers as they are, each with a swatch and its values (§5.1) | The numbers as they are, always |
| 5 | The Render Settings form | In phase 4 (§9), once the submenu of conversions is there | With the rows, in phase 2 |
| 6 | A connection or targets pasted in another stage | Off. They are paths into the stage they were copied in | On when the same paths exist there |
| 7 | What Paste Animation does to the animation that is there | The user picks, each time: Replace, Replace from Current Frame, Merge, Merge from Current Frame (§7.3) | One of them, always |
| 8 | Animation pasted into a stage with another frame rate | The time codes as they are. Frame 10 stays frame 10 | Scaled, so it lasts as many seconds |
| 9 | Keys pasted past the end of the stage's range, or before its start | The range grows to take them in, in the paste's undo step | The range stays, and the log says how many keys are outside it |

Decision 9 follows from 7: a paste from the current frame can end after the stage does.

- **No shortcuts:** `Ctrl+C` and `Ctrl+V` in a field that is being typed in copy and paste its
  text, and stay that. A row's value is copied and pasted from its menu.
- **Why a submenu:** a paste is one click when nothing is lost, nothing happens without the user
  seeing it when something is, and there is no dialog to dismiss.

## 2. What there is today

All checked.

- **One row for nearly every editor.** `PropertyRow` with a `PropertyEditor`
  ([property_row.h](../../src/cpp/usd/include/usdcc/usd/properties/property_row.h),
  [property_editor.h](../../src/cpp/usd/include/usdcc/usd/properties/property_editor.h)) is what the
  Attribute Editor, the Material Editor's Parameters, the transform stack, the Layer Editor's
  properties and the USD Data Types gallery are made of.
- **Copy Value is there, and loses data.** The row's menu (`PropertyRow::contextMenuEvent()`)
  puts `formatValue(value, 6, 64)` on the clipboard: plain text, six decimals, an array cut
  after 64 elements, and no type.
- **Paste Value was planned and not built.** [ATTRIBUTE_EDITOR.md](ATTRIBUTE_EDITOR.md) §4.1
  lists it in the row's menu. The only paste of values is the Array Editor's, which reads the
  clipboard's text line by line (`valueFromText()`, §3).
- **Edits go through the editor's signals.** `AttributeBinding` turns `editStarted`,
  `valueEdited` and `editFinished` into one undo step, a key when the attribute is animated or
  auto-key is on, and the creation of a shader input that isn't authored yet. Rows that aren't
  attributes (the prim's name, kind and active, a reference's file) listen to the same signals.
- **A row knows its type without a binding:** `PropertyEditor::typeInfo().typeName`.
- **An array's row can hold only a summary;** `value()` reads the whole array when asked.
- **What conversions can be built from:** `ValueTypeInfo::classify()`, `numericComponents()`,
  `makeNumericValue()` and the array functions in
  [value_type_info.h](../../src/cpp/usd/include/usdcc/usd/value_type_info.h), and since phase 1
  [value_convert.h](../../src/cpp/usd/include/usdcc/usd/value_convert.h) (§3).
- **Other clipboards:** the Material Editor copies nodes as USDA text under
  `application/x-usdcc-shade-nodes`; keys have the app's own `anim::keyClipboard()`; prims are
  planned under `application/x-usdcc-usda` ([COPY_AND_FLATTEN.md](../in-progress/COPY_AND_FLATTEN.md) §3.1).
- **Keys:** `anim::copyKeys()` and `pasteKeys()` copy the values at chosen keys and paste them
  at a time, onto the attributes they came from or the ones of the same name on other prims.
  `setSamples()` replaces an attribute's animation in the edit target, and `canHaveCurve()`,
  `hasCurve()` and `bakeToSamples()` are there for splines
  ([anim_edit.h](../../src/cpp/usd/include/usdcc/usd/anim_edit.h)).
- **Connections:** `whyNotSource()` says whether a receiver can take a source, and why not: the
  kind of attribute, loops, the material it is in, and the types (`typesMatch()`).
  `prim_actions::connectSource()` connects, one undo step. A connected row is read-only
  ([shade_connections.h](../../src/cpp/usd/include/usdcc/usd/shade_connections.h)).
- **Relationship targets:** a row of pills ([RELATIONSHIPS.md](RELATIONSHIPS.md)).
  `prim_actions::addRelationshipTarget()` adds one or makes it the only one, and
  `RelationshipTargetRules::check()` says what a relationship can target and whether it takes
  one.

**Editors that don't use the row:**

| Editor | What it has | In this plan |
|---|---|---|
| Array Editor dialog | A table of elements, Paste from text | §6 |
| Add Input dialog | A bare `PropertyEditor` for the default | §6 |
| Render Settings, a render view's settings | `RenderSettingsForm`: spin boxes, combo boxes, check boxes | §6 |
| Primvars panel's values | A read-only table, Copy as text | §6, copy only |
| Curve Editor, Dope Sheet, timeline | Keys, with their own clipboard | They stay as they are: §7.3 |
| Variant Editor, Schema Editor, Script Editor | No attribute values | No |

## 3. Converting a value

[value_convert.h](../../src/cpp/usd/include/usdcc/usd/value_convert.h) and `.cpp` in `usdcc_usd`,
beside `value_type_info`, without Qt, so that tests and later Python can use it. Built (phase 1).

```cpp
enum class Fidelity { Same, Lossless, Lossy, Impossible };

struct Conversion {
    PXR_NS::VtValue value;   // of the target's type; empty when Impossible
    Fidelity fidelity = Fidelity::Impossible;
    std::string label;       // "X", "Average", "First of 12": what a menu entry says
    std::string reason;      // why not, when Impossible
};

// Every way `value` of `source` can become a `target`: one, or the choices of a lossy one. Never
// empty: when there is no way, a single Impossible one with the reason.
std::vector<Conversion> conversions(const PXR_NS::VtValue& value, const PXR_NS::SdfValueTypeName& source,
                                    const PXR_NS::SdfValueTypeName& target, const ValueLimits& limits = {});
// A value from text typed or copied elsewhere: "0.5", "1 2 3", "(1, 2, 3)", "true", a path.
PXR_NS::VtValue valueFromText(const std::string& text, const PXR_NS::SdfValueTypeName& target);
// The text that valueFromText() reads back: every digit, every element.
std::string valueAsText(const PXR_NS::VtValue& value);
```

`ValueLimits` is what of `EditorHints` a conversion must respect: the allowed tokens, an int's
named values and the hard range. They hold for a value of the same type too: one past the hard
range is clamped (Lossy), a token that isn't allowed is Impossible. Phase 3 adds the color space
of each side to it, for §5.1. The Array Editor's paste reads each line with `valueFromText()`.

What the text functions take and give:

- **`valueAsText()`**: `true`, `0.5`, `(1, 2, 3)`, a quaternion real part first, a matrix
  `((1, 0), (0, 1))`, an array `[1, 2, 3]`. A number has the fewest digits that read back as the
  same number. A string, token or asset path is itself, and quoted inside an array.
- **`valueFromText()`**: numbers separated by blanks, commas, semicolons or brackets, as many as
  the type has; an array as `[a, b, c]` or one element a line. It is strict where a guess would
  lose something: `3.5` is no int, `300` no `uchar`, and only `true`, `false`, `1` and `0` are
  bools. The Array Editor's paste used to round the first, clamp the second and read any other
  word as false.

### 3.1 The rules

| From | To | The value | Fidelity |
|---|---|---|---|
| A type | The same type | As it is | Same |
| `float3` | `color3f`, `point3f`, `normal3f`, `vector3f`, and back; `float2` and `texCoord2f`; `matrix4d` and `frame4d` | As it is: one C++ type, another role | Same |
| `half`, `float` | `float`, `double` | Cast | Lossless |
| `double` | `float`, `half` | Cast | Lossy if it doesn't read back equal |
| `uchar`, `int`, `uint` | A wider integer, `float` or `double` that holds it | Cast | Lossless |
| An integer | A narrower one | Clamped to its range | Lossy if clamped |
| `float`, `double` | An integer | Rounded, clamped | Lossy if it wasn't whole |
| `timecode` | `double`, and back | The number | Lossless |
| `bool` | A number | 0 or 1 | Lossless |
| A number | `bool` | Not zero | Lossy unless 0 or 1 |
| A number | A vector | In every component; a `color4`'s alpha is 1 | Lossless |
| A vector | A number | **A choice:** each component, the average, the length; a color's luminance | Lossy |
| A vector of 2 or 3 | A longer one | The rest 0; a `color4`'s alpha 1 | Lossless |
| A vector of 3 or 4 | A shorter one | The first components | Lossy |
| A vector, a quaternion, a matrix | The same shape in another precision | By component, as numbers are | As numbers are |
| A quaternion | `matrix3d`, `matrix4d` | The rotation | Lossless; Lossy if its length wasn't 1, Impossible if 0 |
| `matrix3d`, `matrix4d` | A quaternion | The rotation, of a matrix that is one | Lossy otherwise; Impossible for a matrix without one |
| `matrix3d` | `matrix4d` | The upper left, the rest identity | Lossless |
| `matrix4d` | `matrix3d` | The upper left | Lossy if it had a translation |
| `token` | `string` | The text | Lossless |
| `string` | `token` | The text; with allowed tokens, only one of them | Lossless, or Impossible |
| `string`, `token` | `asset` | The path as written | Lossless |
| `asset` | `string`, `token` | **A choice:** as written, or resolved, when it did resolve | Lossless |
| `string`, `token` | A number, vector, quaternion, matrix, `bool` | `valueFromText()` | Lossless, or Impossible |
| A number, vector, quaternion, matrix, `bool` | `string` | `valueAsText()` | Lossless |
| A value | An array of its type, or of one it converts to | One element | As the element, Lossless at best |
| An array of one element | A value | That element | As the element, Lossless at best |
| A longer array | A value | The first element, labelled "First of 12" | Lossy |
| An array | An array of another type | Element by element | The worst of its elements |
| Anything | `opaque`, `group`, an unknown type | None | Impossible |

- **A hard range clamps,** and that makes the conversion Lossy.
- **An int with named values** (an MDL enum) takes only one of its numbers.
- **A quaternion's order:** real part first, as `numericComponents()` gives it. A quaternion and a
  `float4` are not converted by component, as nothing says which of the four is the real part.
- **An array of a million elements** is converted in one pass, with no copy when the fidelity is
  Same.

## 4. On the clipboard

`properties/value_clipboard.h` and `.cpp` in `usdcc_usd_ui`.

- **`application/x-usdcc-value`:** the USDA text of a layer with one attribute, so the type, its
  role, arrays and asset paths are exact, and another usdcc window reads it:

  ```usda
  #usda 1.0
  (
      customLayerData = {
          string "usdcc:from" = "/World/Ball.primvars:displayColor"
          string "usdcc:anchor" = "C:/show/shots/010"
          token "usdcc:colorSpace" = "lin_rec709_scene"
      }
  )
  over "value"
  {
      custom color3f[] value = [(1, 0.5, 0.2)]
  }
  ```

- **Plain text:** `valueAsText()`, for a text editor or a field being typed in. An array of more
  than 10 000 elements gets `formatValue()`'s summary instead.
- **In one usdcc, nothing is written as text.** The clipboard holds a `QMimeData` of our own
  with the `VtValue` in it, which shares an array's data, and gives the USDA and the text only
  when another program asks (`retrieveData()`). A paste in the same process takes the value.
- **Text from elsewhere** is a `string` to convert: `0.2 0.4 0.8` copied from a mail pastes onto
  a `color3f`.
- **`usdcc:anchor`** is the folder of the layer the asset path was authored in (decision 3):
  a relative path is rewritten for the edit target with `assetPathForFile()`; a path that isn't
  relative, or a layer that isn't saved, keeps it as written.
- **Copy Value copies only the value at the stage's time,** and a fallback when nothing is
  authored. An attribute's animation has its own entry (§7.3).

## 5. The row

- **`PropertyEditor::applyValue(value)`**, public: `setValue()`, then the three signals of a
  single edit. A paste is then an edit like any other: one undo step, a key on an animated
  attribute, a shader input created by its first paste, and the rows that aren't attributes work
  with no code of their own.
- **`PropertyEditor` keeps the `EditorHints`** it was made with, for the limits of §3.
- **The menu:**

  | Entry | When |
  |---|---|
  | **Copy Value** | Always, read-only and connected rows included |
  | **Paste Value** | The clipboard's value is Same |
  | **Paste Value (`int` → `double`)** | Lossless, and one way to do it |
  | **Paste Converted ▸** `X: 0.5`, `Average: 0.4`, `Luminance: 0.42` | Lossy, or a choice |
  | **Paste Value**, greyed, the reason in its tooltip | Impossible, read-only, connected, nothing to paste |

- **The undo step** is named "Paste %1", from a description `AttributeBinding` is given for the
  next gesture.
- **No shortcut** (decision 2).
- **A text field's own menu** (Qt's, on a right click inside a `QLineEdit`) stays. The row's is
  reached from the label and everywhere else in the row, as today.

### 5.1 Colors

- **A swatch on every entry that pastes a color:** the menu entry's icon is the color it would
  give, as the row's own swatch shows one (`ColorManagement::toPicker()`,
  [COLOR_MANAGEMENT.md](COLOR_MANAGEMENT.md) §7), and its text the values. A color the swatch
  can't show (above 1) has the swatch's corner mark. An array shows its first color.
- **Two color spaces** (decision 4). The clipboard records the space the copied color is in
  (`usdcc:colorSpace`, from `EditorHints::colorSpace`), and the row knows its own. When they
  differ, the paste is a submenu:

  | Entry | The value pasted |
  |---|---|
  | **Paste Value ▸** ■ `Converted to lin_rec709_scene: 0.61, 0.33, 0.12` | The same color, in the row's space |
  | ■ `Numbers as They Are (lin_ap1_scene): 0.5, 0.3, 0.1` | The same numbers, which are another color there |

  The two swatches show the difference before anything is pasted.
- **The conversion** is `GfColor`'s, the one the editor already does between an attribute's
  space and the working space (`usdToWorking()`, `workingToUsd()`). It is in `conversions()`
  (§3), which is given both spaces and returns both entries, so tests reach it without a
  widget.
- **One entry, Paste Value,** when the spaces are the same, when either is `data`, `raw`,
  `identity`, `unknown` or a name OpenUSD doesn't know, and when the copy isn't a color (a
  `float3` pasted onto a `color3f` has no space to convert from).
- **With another conversion** (a `color3f` onto a `color4f`, a `double` color onto a `float`
  one) the submenu has both entries converted that way too.
- **Colors in animation** (§7.3): the choice is made once and applies to every key.

## 6. The other editors

| Editor | What changes |
|---|---|
| Attribute Editor, with the prim's header, composition and transform stack rows | Nothing more: §5 |
| Material Editor, Parameters | Nothing more: §5. `Ctrl+C` and `Ctrl+V` in the graph stay the nodes' |
| USD Data Types gallery | Nothing more: §5. Every type next to every other, to try a paste by hand |
| Layer Editor, properties | Read-only rows: Copy Value in the new format, no paste |
| Array Editor dialog | Paste takes a copied array of any element type that converts, a copied value as one more element, and text as today; Copy, of the selected rows or all |
| Add Input dialog | The default's field gets the menu, from a function the row uses too |
| `RenderSettingsForm` | A menu on each row's label: Copy Value and Paste Value, through `fieldValueOf()`, which already makes a value the field's type |
| Primvars panel | Copy puts the selected rows on the clipboard as an array too |

## 7. Animation, connections and targets

What a row has besides a value. Each has its own entries in the row's menu, and **Paste Value**
never pastes one of them, so it is always clear what a paste writes.

| Entry | When |
|---|---|
| **Copy Animation** | The attribute is animated |
| **Paste Animation ▸** Replace, Replace from Current Frame, Merge, Merge from Current Frame | The clipboard has animation, and its values convert (§3) |
| **Paste Connection (`Tex.outputs:rgb`)** | The clipboard has a source this row can take |
| **Copy Targets** | A relationship's row with targets |
| **Paste Targets ▸** Replace, Add | The clipboard has prim paths |

Greyed with the reason in the tooltip otherwise, as Paste Value is.

### 7.1 Where a copy came from

- **One property on the clipboard.** The layer of §4 holds the property as USD writes it, so
  nothing new is invented: `value.timeSamples` or `value.spline` for animation, `value.connect`
  for a connection, and `rel targets = [...]` for a relationship.
- **`usdcc:stage`** in its `customLayerData` is the identifier of the root layer of the stage
  the copy was made in. A connection and targets are paths into that stage, and (decision 6)
  they paste only into a stage with the same root layer: the one they came from, or the same
  file open in another window. A stage in memory has an identifier no other window has.
- **Values and animation carry no path,** so they paste into any stage.

### 7.2 Relationship targets

- **Copy Targets** puts the paths on the clipboard, and one path a line as plain text.
- **Paste Targets ▸ Replace** makes them the relationship's targets; **Add** appends the ones it
  doesn't have. One undo step, through a new `prim_actions::setRelationshipTargets()` beside
  `addRelationshipTarget()`. A row that isn't authored yet is created by the paste, as adding a
  target creates it today.
- **A relationship that takes one target** (the rule's `single`) has **Paste Target** alone,
  for a clipboard with one path.
- **Every path must be a prim of this stage.** What `RelationshipTargetRules::check()` finds
  wrong with one is shown on its pill, as for a target added any other way.
- **Plain text works too:** a prim path from the Outliner's Copy Prim Path, or several lines of
  them, paste as targets. And targets paste onto a `string` or `token` as the path, onto their
  arrays as one element a path.

### 7.3 Animation

- **Copy Animation** takes every key of the composed attribute, in stage time: its time
  samples, or its spline when one drives it.
- **Paste Animation ▸** writes them to the row's attribute, in one undo step named after the
  way picked ("Replace Animation of %1"). Four ways (decision 7):

  | Way | The animation that is there | The copied keys land |
  |---|---|---|
  | **Replace** | Goes, in the edit target | At the times they were copied at |
  | **Replace from Current Frame** | Goes, in the edit target | The earliest at the frame shown, the others as far after it as they were |
  | **Merge** | Stays; a key at the time of a copied one is replaced by it | At the times they were copied at |
  | **Merge from Current Frame** | Stays; a key at the time of a copied one is replaced by it | The earliest at the frame shown, the others as far after it as they were |

- **Replace** is `setSamples()`, which takes the edit target's samples and spline away first. A
  weaker layer's animation is left in its layer and no longer shows.
- **Merge** sets each key with `anim::setValue()` and auto-key, as `pasteKeys()` does: a weaker
  layer's animation is copied into the edit target first (`localizeAnimation()`), and an
  attribute that wasn't animated keeps its default and gets the keys. Merge from Current Frame
  is the timeline's paste, onto any attribute.
- **The stage's range grows** (decision 9) when a key lands before its start or after its end,
  as a paste from the current frame can: the root layer's `startTimeCode` or `endTimeCode`
  is written in the paste's undo step, which records both layers
  (`UndoManager::apply()` for several). A stage without an authored range gets a wider playback
  range instead, which no layer holds.
- **Another type converts key by key,** by the rules of §3. A choice (a vector to a number: X,
  the average) is made once and applies to every key: the submenu lists the choices first, one
  of them ticked, then the four ways. Whether a paste is Lossless is judged from the two types
  and the first key, not from every key.
- **A curve stays a curve** with Replace, when the target can have one (`canHaveCurve()`: a
  `float`, `double` or `half`), its knots and tangents kept and moved in time, the values cast.
  A `TsSpline` can't be given another value type, so one of the target's type is built and each
  knot copied into it with its interpolation, tangents and custom data (tried: §11).
- **A curve merged into a curve** adds its knots to the target's spline, with their tangents
  (tried: §11).
- **A curve onto anything else,** and a curve merged into time samples, is pasted as the
  samples `bakeToSamples()` would give: one at every whole frame and at each knot, then
  converted.
- **Animated arrays** (a cache's points) cost nothing to copy in one usdcc: the keys share the
  arrays' data. As text they follow the limit of §4.
- **Another stage:** the time codes are pasted as they are (decision 8), and the log says so
  when the two stages' time codes per second differ.
- **The timeline's and the Dope Sheet's copy and paste stay.** They move chosen keys in time,
  between attributes of one name ([ANIMATION.md](ANIMATION.md)); this copies all of one
  attribute's animation onto any other.

### 7.4 Connections

- **Copy Value on a connected row** records its source, besides the value. **On a shader
  output's row** it records the output itself, so an output can be copied and pasted onto the
  inputs it should feed.
- **Paste Connection** calls `prim_actions::connectSource()`: one undo step, replacing the
  receiver's source. A definition's input that isn't authored yet is created by it, as the
  connect button does.
- **It is offered when `whyNotSource()` has nothing to say:** the row is a receiver, the source
  is one it can take (not its own prim's, no loop, inside its material), and the types match.
  Otherwise the entry is greyed and the tooltip gives that reason.
- **No conversion.** `typesMatch()` ignores roles (`color3f` and `float3` connect) and nothing
  else: a `float` doesn't connect to a `float3`. Putting a node in between is not planned here.
- **Paste Value on a connected row stays off:** its value has no effect while it is connected.
- **UsdShade's connections only,** as the rows show them.

## 8. Tests

- **`value_convert_test.cpp`** in `usdcc_tests`:
  - Every type of `canonicalValueTypes()` to every other, from `sampleValue()`: a value that
    holds exactly the target's C++ type, or Impossible with a reason, and never a crash.
  - A type to itself is Same and equal. A Lossless conversion and back is equal.
  - One case per row of §3.1, and the limits: a token that isn't allowed, a number outside a
    hard range, an int that isn't one of the named values.
  - `valueFromText(valueAsText(v))` is `v` for every type.
- **`value_clipboard_test.cpp`** in `usdcc_ui_tests`: the USDA text and back for every type, an
  array of a million points copied without its text being made, and plain text from elsewhere.
- **`value_paste_test.cpp`** in `usdcc_ui_tests`, on the rows of an Attribute Editor:
  - Copy on one row and paste on another of the same type: the attribute has the value, in one
    undo step, and undo takes it back.
  - A Lossless paste, and a Lossy one through the submenu's entry.
  - Paste is off on a read-only and on a connected row.
  - A color copied in one color space and pasted in another: two entries, each with a swatch;
    the converted one gives the same color in the working space, the other the same numbers.
    One entry when the spaces are the same or one of them is `raw`.
  - A paste on an animated attribute sets a key; on a shader input not authored yet, creates it.
- **Targets,** in `relationship_editor_test.cpp`: Replace and Add, each one undo step; a
  relationship that takes one target; a prim path as plain text; a path that isn't a prim of
  the stage is refused; off in another stage.
- **Connections,** in `value_paste_test.cpp`: an input's source pasted onto another input;
  a shader output copied and pasted onto an input; an input not authored yet is created;
  refused for a type that doesn't match and for a loop, with `whyNotSource()`'s reason.
- **Animation,** in `anim_paste_test.cpp` beside the `anim_edit` tests, and the menu in
  `value_paste_test.cpp`:
  - Samples onto an attribute of the same type, and of another: every key converted.
  - Each of the four ways, one undo step each: Replace leaves only the copied keys; Merge
    keeps the keys between them and replaces one at a copied key's time; from the current
    frame the earliest key is at that frame and the spacing is kept.
  - A paste that ends after the stage's range makes it longer, and undo puts it back.
  - A curve onto a `double` stays a curve; onto a `float3` it becomes samples.
  - Into a stage with another frame rate: the time codes are the same.
- **The clipboard's text and back,** in `value_clipboard_test.cpp`: time samples, a spline, a
  connection and targets.
- **By hand:** Debug > USD Data Types, and a paste between two usdcc windows.

## 9. Phases

| Phase | What | Done when |
|---|---|---|
| **1. Conversions** (built) | §3, the Array Editor's paste moved onto it | `value_convert_test` passes |
| **2. Copy and paste in the row** (built) | §4; §5 for Same and Lossless | The Attribute Editor, the Material Editor's Parameters, the transform stack and the gallery copy and paste; `value_clipboard_test` and the row's tests pass |
| **3. Conversions that lose something** (built) | The submenu; quaternions and matrices; a vector to a number; colors of two spaces and the swatches (§5.1) | Each choice shows the value it gives |
| **4. The other editors** (built) | §6: the Array Editor, the Add Input dialog, `RenderSettingsForm`, the Primvars panel | Each one's test |
| **5. Pages** (written) | [ATTRIBUTE_EDITOR.md](ATTRIBUTE_EDITOR.md) §4.1, [MATERIAL_EDITOR.md](MATERIAL_EDITOR.md) §7.1, [COLOR_MANAGEMENT.md](COLOR_MANAGEMENT.md) §7. `CHANGELOG.md` is written when a version is released | |
| **6. Targets and connections** (built) | §7.1, §7.2, §7.4; [RELATIONSHIPS.md](RELATIONSHIPS.md), [ATTRIBUTE_EDITOR.md](ATTRIBUTE_EDITOR.md) §4.3 | Their tests pass; both are off in another stage |
| **7. Animation** (built) | §7.3; [ANIMATION.md](ANIMATION.md) | Its tests pass; whether a curve keeps its tangents in another type is known |

Each phase was meant as a pull request that leaves the app working. Phase 1 is a commit of its
own; phases 2 to 7 were built in one go. Phases 6 and 7 need phase 2, and phase 7's conversions
need phase 3.

## 10. Not in this plan

- **Several attributes at once:** copying a prim's or a section's values and pasting them onto
  another prim by name.
- **A node put in between** to connect two types that don't match.
- **One key clipboard:** the timeline's and the Dope Sheet's stay their own.
- **Keyboard shortcuts** (decision 2).

## 11. What was built

**Try it:** select a prim, right-click an attribute's row in the Attribute Editor and pick
**Copy Value**; right-click another row and pick **Paste Value**. Debug > USD Data Types has a
row of every type to try the conversions on.

| Piece | Where | Notes |
|---|---|---|
| Conversions | [value_convert.h](../../src/cpp/usd/include/usdcc/usd/value_convert.h), `usdcc_usd`, Qt-free | §3. `ValueLimits::sourceColorSpace` and `targetColorSpace` give a color both ways (§5.1) |
| The clipboard | [value_clipboard.h](../../src/cpp/usd/include/usdcc/usd/properties/value_clipboard.h), `usdcc_usd_ui` | `CopiedProperty`, `copyProperty()`, `copiedProperty()`; the USDA layer of §4 with `propertyAsUsda()` and `propertyFromUsda()`; `pathsFromText()` |
| The entries | [value_menu.h](../../src/cpp/usd/include/usdcc/usd/properties/value_menu.h) | `pasteOffer()` is what a paste offers, without a widget. `addValueActions()` is Copy Value and Paste Value for a `PropertyEditor`, `addPasteActions()` for anything else that takes a value. `swatchOf()` and `swatchIcon()` |
| The row | `PropertyRow::populateMenu()`, `setValueEntries()`, `setCopyDetails()`, `setClipboardMenu()` | The value's entries first, then what the row's owner adds, then Copy Property Path. `PropertyEditor::applyValue()` is the paste; the binding names its undo step from `editDescription()` |
| Animation | `anim::copyAnimation()`, `anim::pasteAnimation()`, `anim::growTimeRange()` in [anim_edit.h](../../src/cpp/usd/include/usdcc/usd/anim_edit.h); `prim_actions::pasteAnimation()` | The first three are Qt-free. The last is the undo step, the stage's range and the log line about two frame rates |
| Targets | `prim_actions::setRelationshipTargets()` | Replace or Add, one undo step |
| The Attribute Editor's entries | `PropertySheet::wireClipboard()` | Copy Animation, Paste Animation, Paste Connection, Copy Targets, Paste Targets. The Material Editor's Parameters are the same sheet |

**What the two open questions of §7.3 came to:**

- **A curve in another value type keeps its shape.** `anim_paste_curves` pastes a `double`
  curve onto a `float`: a spline of floats with the same knots, tangent widths and slopes, and
  the same value between two knots. From the current frame the knots move and the shape stays.
- **A curve merged into a curve keeps the pasted knots' tangents** among the target's knots.

**Where it differs from the plan:**

- **Copy Animation copies the animation alone,** not the value at the stage's time with it, so
  Paste Value has nothing to paste after it. What a paste writes is then always what the entry
  says.
- **A spline's inner loop isn't pasted.** OpenUSD 26.11 deprecates inner loops; the knots are
  pasted, and the loop over them is not.
- **Which rows have which entries:** Copy Animation and Paste Animation on an attribute's row,
  Paste Connection on a receiver's (an input, or a container's output), Copy Targets and Paste
  Targets on a relationship's. A row that could never use an entry doesn't show it greyed.
- **A shader output's row has Copy Value alone,** which copies the output's path. Applied
  Schemas has none of the entries: its pills are no value.
- **Copy Value's plain text for animation is empty:** another program gets nothing from a copy
  of keys. The USDA layer has them.
- **The Array Editor's button is Paste,** not Paste Lines, and there is a **Copy** beside it.
  Where a paste gives a choice (a `float3[]` onto a `float[]`), a menu at the pointer asks which.
- **The render settings form converts to the type of the field's widget** (a bool, an int, a
  double, a token for a choice, a `color3f`), then `fieldValueOf()` makes it the field's own. A
  value past the field's range is a Paste Converted entry that shows the clamped value.
- **The Primvars panel's Copy** puts the rows of the first selected column that holds values on
  the clipboard as an array of that primvar's type, beside the cells' text it always copied.
- **The tests of §8 are in other files than first planned:** `value_paste_test.cpp` has the
  rows, colors, connections, the animation menu, the Array Editor, the Add Input dialog and the
  render settings form; `anim_paste_test.cpp` the animation without a widget;
  `relationship_editor_test.cpp` the targets; `primvars_panel_test.cpp` the table's copy.

**Not covered:**

- **Two usdcc windows.** A copy read by another process is tested from its USDA text, as the
  other window gets it; the system clipboard between two processes was not run.
- **A render view panel's settings:** whether a paste there can be undone is its owner's
  `edited()`, as for a value typed.
- **OpenUSD 26.08:** built and tested with 26.11 only.
