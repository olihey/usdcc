# User Guide

The guide for people who use usdcc, as opposed to the plans in this folder, which are for
people who build it. A website made from Markdown pages, with screenshots the app takes of
itself.

**Status:** a pilot, 2026-11-29: the site's skeleton, the screenshot scripts and six pages
(getting started, the interface, viewport navigation; render nodes, the relay, and how to
render on other machines). Not published anywhere yet (§6).

## 1. Where things are

| | |
|---|---|
| `docs/user/pages/*.md` | The pages. `index.md` is the front page |
| `docs/user/pages/images/*.png` | The screenshots, checked in. Made by §3, never by hand |
| `docs/user/pages/sample/table.usda` | The scene the pages work with, which a reader downloads from the site |
| `docs/user/screenshots.py` | Takes the screenshots, inside usdcc |
| `docs/user/network_screenshots.py` | Takes the render network's, inside usdcc, with a relay, a queue server and nodes around it (§3.1) |
| `docs/user/mkdocs.yml`, `requirements.txt` | The site: its navigation and theme, and the pinned MkDocs |
| `tools/user_guide.py` | Runs them: `screenshots`, `network-screenshots`, `build`, `serve` |
| `docs/user/site/` | The built site. Not checked in |

## 2. Writing a page

- **For someone using the app**, who hasn't read the code or the plans. A page says what to
  click and what happens. Names are the ones on screen, in bold: **File > Open Stage...**.
- **Facts come from the app.** The plans in `docs/` say what was intended and are sometimes
  ahead of the code: check a menu's name, a shortcut or a default in the running app
  (`usdcc.settings.get()`, the menus) before writing it down.
- **Keys** are written `++ctrl+o++` (the `pymdownx.keys` extension), as Windows and Linux
  name them. The front page says what they are on macOS.
- **One sample scene** for every page, `sample/table.usda`, unless a page needs what it
  doesn't have.
- A new page is a file in `pages/` and a line under `nav:` in `mkdocs.yml`. The build is
  strict: a broken link or a page missing from `nav` fails it.

## 3. Screenshots

```
python tools/user_guide.py screenshots
python tools/user_guide.py screenshots --only outliner --only attributes
```

starts the built usdcc with a profile of its own (`USDCC_TEST_PROFILE=userguide`), no plugins
and no startup scripts, and runs `docs/user/screenshots.py` in it with `--script`. The app
quits when the pictures are written.

- **A picture is the window's own**, from `usdcc.app.grab_window(path, widget=None, rect=None)`:
  the widgets as they draw themselves, with each viewport's last frame in its place
  (`captureWindowPreview()`, [SESSIONS.md](SESSIONS.md) §6.2). Nothing on the screen gets into
  it, and the window needn't be in front. A dialog is a window of its own and is grabbed with
  Qt's `QWidget.grab()`.
- **One function a picture** in `screenshots.py`, listed in `SHOTS`. It puts the app in the
  state to show (`workspace()`, `select()`, `frame()`) and calls `grab(name)`, with a
  rectangle for a part of the window and `callouts` for numbered marks.
- **The window is 1440 x 900 points**, and the pictures as sharp as the screen: 2880 x 1800
  pixels on a Mac's display. Numbers are formatted as English, whatever the machine's
  language.
- **They are checked by eye.** After a change to the UI, run it and look at what
  `git status` says changed. A picture's bytes can differ between two runs with nothing
  changed (a renderer's frame isn't the same to the bit), so this is not a test.

### 3.1 The render network's

```
python tools/user_guide.py network-screenshots --queue-output /Users/Shared/usdcc-guide/renders
```

The pages on `usdcc_node` and the relay show programs working together, so their pictures
come from real runs on this machine's loopback, in a temporary folder:

1. `usdcc_node render` renders the sample: `node-render.png`.
2. A relay (`usdcc_peers.relay`, through `uv` when there is one), the app hosting a render
   room through it, and a `usdcc_node serve` joining by the room's relay link. The app renders
   a frame on the node: Settings > Peers, the Host dialog, the Swarm panel while the node
   renders, the Render Queue after.
3. A `usdcc_node queue` with a node, the app joining its room and sending it a frame: Render
   Settings' Render box, the Render Queue, and the queue's web page, taken by a headless
   Chromium (Edge, Chrome or Brave) when there is one.

The artist is "Anna" and the relay shown is `wss://relay.studio.example`, whatever this
machine's are. `--queue-output` is where the queue writes, which its web page shows: pick a
path that says nothing about the machine (the default is a temporary folder). It takes about
two minutes, and checks on the way that each part works: a node that doesn't join or a job
that doesn't end stops it.

## 4. The site

```
python tools/user_guide.py build     # into docs/user/site
python tools/user_guide.py serve     # http://127.0.0.1:8000, rebuilt on a change
```

MkDocs with the Material theme, at the versions `docs/user/requirements.txt` pins. With
`uv` on PATH nothing has to be installed first; else
`pip install -r docs/user/requirements.txt`.

## 5. Limits

- **The pictures show macOS**, where they were taken: its window buttons, no menu bar in
  the window, and ⌥ for Alt in a few places. The pages say where Windows and Linux differ.
- **A menu that is open isn't in a picture.** It is a window of its own; a page names the
  menu's entries in text.
- **What needs a renderer or a pack this machine lacks** (RTX, Arnold, V-Ray) can't be
  pictured here.

## 6. Not done

1. **Publishing.** A workflow that builds the site and puts it on GitHub Pages, on a push to
   `master` that changes `docs/user/`.
2. **Help > User Guide** in the app, opening the published site.
3. **The other pages:** one per panel, and task guides (referencing an asset, materials,
   layers, animation, rendering in the app). The hub (`usdcc-hub`) and the Peers panel's chat
   aren't covered yet; the relay page mentions them only in passing.
4. **Screenshots in CI**, so they can't go stale: the app needs a GPU for the viewport,
   which the hosted runners for Linux don't have.
5. **Material for MkDocs ends its support on 2027-05-05**; its makers' successor is
   Zensical, which reads the same `mkdocs.yml`. The pages are plain Markdown, so moving is a
   change to §4 only.
