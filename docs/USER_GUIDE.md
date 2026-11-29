# User Guide

The guide for people who use usdcc, as opposed to the plans in this folder, which are for
people who build it. A website made from Markdown pages, with screenshots the app takes of
itself.

**Status:** a pilot, 2026-11-29: the site's skeleton, the screenshot script and three pages
(getting started, the interface, viewport navigation). Not published anywhere yet (§6).

## 1. Where things are

| | |
|---|---|
| `docs/user/pages/*.md` | The pages. `index.md` is the front page |
| `docs/user/pages/images/*.png` | The screenshots, checked in. Made by §3, never by hand |
| `docs/user/pages/sample/table.usda` | The scene the pages work with, which a reader downloads from the site |
| `docs/user/screenshots.py` | Takes the screenshots, inside usdcc |
| `docs/user/mkdocs.yml`, `requirements.txt` | The site: its navigation and theme, and the pinned MkDocs |
| `tools/user_guide.py` | Runs both: `screenshots`, `build`, `serve` |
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
   layers, animation, rendering).
4. **Screenshots in CI**, so they can't go stale: the app needs a GPU for the viewport,
   which the hosted runners for Linux don't have.
5. **Material for MkDocs ends its support on 2027-05-05**; its makers' successor is
   Zensical, which reads the same `mkdocs.yml`. The pages are plain Markdown, so moving is a
   change to §4 only.
