# Arnold pack in CI

Building the Arnold pack (hdArnold and its three sibling plugins, `deps/usd-plugins/arnold.json`)
in CI, without the Arnold SDK ever reaching the public repository.

**Status (2026-11-28): set up and working, and published as a download in the app.** The pin
says `"publish": true` since then, on the maintainer's decision, with the question to Autodesk
(phase 4) still to be sent: §6, "Published". The packs for it are copied by hand from the
private release to `olihey/usdcc`'s OpenUSD release; the workflow doesn't do that yet (phase 5).

**As it was set up (2026-11-26).** The private repository `olihey/usdcc-arnold` holds
the three trimmed 7.5.4.2 SDKs and a workflow, run by hand, that builds the pack for Windows x64,
macOS arm64 and Linux x64 with this repository's tools and pin, refuses a pack holding any SDK
file, checks each over CI's OpenUSD, rendering a frame with Arnold on each of the three, and keeps
them in a private release named as that OpenUSD asset (`deps/usd-70c45e83b-76ce049f`). The macOS
and Linux packs also render in usdcc's viewport. The pack stays
`local`: `deps-usd-plugins.yml` leaves it out. What's left:
phase 4, asking Autodesk (§7).

| Phase | State |
|---|---|
| 1. The private repository and its SDKs | Done |
| 2. The workflow, all three platforms, each rendering a frame | Done |
| 3. A CI-built pack in usdcc | Done on macOS and Linux (x86-64, in a container); Windows not tried in usdcc |
| 4. Ask Autodesk: CI download, and publishing the plugins | Open, for the maintainer |
| 5. Publish as a download in the app | Done 2026-11-28, before 4; the copy to the public release is by hand |

## 1. Decisions

- **The Arnold core is never shipped.** Not `ai.dll`, `libai.dylib`, nor any other SDK file, in
  any pack, artifact or release. The user names their own Arnold in Settings > Renderers >
  Arnold, as now. §6 says why.
- **The build runs in a private repository of its own**, which also holds the SDK. The public
  repository gets no secret and no step that touches the SDK. Rejected: keeping only the SDK
  private and building in `olihey/usdcc`. Its artifacts would be public (any signed-in GitHub
  user can download a public repository's artifacts), which publishes hdArnold before §6.3 is
  settled, and every edit of a public workflow holding a secret needs care with logs, caches
  and forks.
- **The private workflow builds with the public repository's own tools**, at a ref it is given:
  `tools/ci/usd_plugin_asset.py`, `tools/build_usd_plugin.py`, `tools/ci/check_usd_plugin.py`.
  The pin stays in `olihey/usdcc`, so a local build and CI's are the same build, as for every
  other pack.
- **Its packs are kept as release assets of the private repository**, under the same names
  `usd_plugin_asset.py` gives (`usdplugin-arnold-<commit>-<hash>-<platform>-py313.zip`) and in a
  release named as the OpenUSD asset's tag (`deps/usd-…`), so a pack is tied to the OpenUSD it was
  built against.
- **Platforms: `win64`, `macos-arm64` and `linux-x64`**, the pin's. Windows arm64 later (§7).

## 2. The private repository

`olihey/usdcc-arnold`, created 2026-11-26. Private; collaborators only people who
hold an Arnold licence of their own: access to the repository hands over the SDK, which the
Terms of Use forbid (§8.1, "make available … to a third party").

```text
usdcc-arnold/
  README.md                     what this is, who may have access, how to install a pack
  .github/workflows/arnold.yml  the build (§3)
  sdk.json                      which SDK archive each platform uses, with its SHA-256
```

The SDKs are release assets of a release `sdk` (not in Git: `ai.dll` is 174 MB and GitHub refuses
files over 100 MB; release assets allow 2 GiB each and have no bandwidth quota, which LFS has):

Uploaded 2026-11-26, all three trimmed from Autodesk's 7.5.4.2 SDKs (GitHub's SHA-256 checked
against the local archive's):

| Asset | Size | Unpacked (whole SDK) | SHA-256 |
|---|---|---|---|
| `Arnold-7.5.4.2-darwin-trimmed.tgz` | 180 MB | 350 MB (1.2 GB) | `f16aa14ed9a9e23ba5aba2badcf6aa4ea40037e6c7794ba477e472f39b4ba570` |
| `Arnold-7.5.4.2-windows-trimmed.zip` | 136 MB | 217 MB | `7ef63f163785a39e1bfb5496f62bcacc5356723c2aadef226617e8b56c7382f7` |
| `Arnold-7.5.4.2-linux-trimmed.tgz` | 148 MB | 259 MB | `b54e9c04f81e918e821c8755d3defe5834acd974f18cee811643ecd40e91026a` |

Each holds one folder, `Arnold-7.5.4.2-<darwin|windows|linux>/`. The whole SDKs stay on the
maintainer's machine. Trimmed to what the build and the check need (§5 item 3):

- `include/` and `EULA.txt`;
- the core: `bin/libai.dylib` (macOS), `bin/ai.dll` and `lib/ai.lib` (Windows), `bin/libai.so`
  (Linux);
- what the core loads from beside it, read from its imports (`otool -L`, `llvm-objdump -p`);
  none of these loads anything else from the SDK:
  - macOS: `libcer.dylib`, `libAdClmHub.3.dylib`, `libAdskLicensingSDK.10.dylib`;
  - Windows: `cer.dll`, `AdClmHub_3.4.0.dll`, `AdskLicensingSDK_10.0.1.dll`,
    `aiOpenImageDenoise_core.dll`;
  - Linux: `libcer.so`, `libAdClmHub.so.3`, `libAdskLicensingSDK.so.10`,
    `libaiOpenImageDenoise_core.so.2.5.0` (found through its `$ORIGIN` rpath);
- `bin/kick` and `bin/maketx` (`.exe` on Windows): arnold-usd's `FindArnold.cmake` requires both
  to exist, though the build doesn't run them.

The pin's SDK `files` lists the core, `kick`, `maketx`, two headers and `EULA.txt`, so an SDK
trimmed too far fails at the start with a message, not in CMake.

Tried on macOS only: hdArnold built from the trimmed SDK is the same 13 files as from the whole
one, and the core starts and stops (`AiBegin`, `AiEnd`) from it. Windows and Linux are first
tried by the workflow's own run.

## 3. The workflow

`arnold.yml`, started by hand (`workflow_dispatch`) with two inputs: the `olihey/usdcc` ref
(default `master`) and `replace` (build again over a pack already there). One job per platform,
`windows-2022`, `macos-26` and `ubuntu-24.04`, as `deps-usd-plugins.yml`'s, whose steps it copies
(on Ubuntu its packages too, `patchelf` among them for the `$ORIGIN` RUNPATHs). While that
repository's variable `MACOS_RUNNER` is set, macOS uses the runner with that label
([CI.md](../CI.md) §9):

1. **Check out** `olihey/usdcc` at the ref, into the workspace (public: no token).
2. **Name the pack**: `python tools/ci/usd_plugin_asset.py arnold --github-output` gives `name`,
   `zip`, `tag`, `usd_zip`, `python`.
3. **Already built?** The private release `tag` has `zip`: stop, unless `replace`.
4. **Set up Python** (`python`, 3.13.12), and on macOS `brew install ninja uv`; as
   `deps-usd-plugins.yml` does on each system.
5. **Fetch OpenUSD**: `gh release download <tag> --repo olihey/usdcc --pattern <usd_zip>`
   (public), unzipped into `$RUNNER_TEMP/deps/usd`.
6. **Fetch the SDK**: `gh release download sdk --pattern <its archive>` with the job's own
   `GITHUB_TOKEN` (the repository's own release, so no extra secret), its SHA-256 checked against
   `sdk.json`, unpacked into `$RUNNER_TEMP/arnold`. Never printed, cached or uploaded.
7. **Build**: `python tools/build_usd_plugin.py arnold --usd-install … --work … --pack-dir …
   --sdk arnold=$RUNNER_TEMP/arnold`.
8. **Zip**, as `deps-usd-plugins.yml` (`zip -r -y` on macOS, `7z` on Windows).
9. **No SDK file in it**: fail if the zip holds any file whose name is in the SDK's `bin/` or
   `lib/` (`ai.dll`, `libai.dylib`, `ai.lib`, the licensing libraries). The pack is 13 files today.
10. **Check it over OpenUSD**: unzipped elsewhere, build folders deleted,
    `python tools/ci/check_usd_plugin.py arnold --usd … --pack-dir … --sdk arnold=$RUNNER_TEMP/arnold
    --forbid … --forbid …`. It preloads the core, checks the four plugins and the
    `HdArnoldRendererPlugin` delegate are there, and renders `test_data/arnold/check.usda` (the
    scene Cycles' check renders: a mesh, a sphere, a cube, a dome and a distant light, a red
    UsdPreviewSurface) through UsdImaging without a GPU, 320 pixels wide, wanting a mean of at
    least 0.05 (the pin's `check.render`). Results in §7, phase 2.
11. **Keep it**: `gh release create <tag>` in the private repository if it isn't there, then
    `gh release upload <tag> <zip> --clobber`.
12. **Clean up**: the unpacked SDK is deleted, whatever became of the job, as a self-hosted
    runner isn't thrown away after it. While the job runs, other jobs of the same user on that
    machine could read it.

`ARNOLD_LICENSE_ORDER=none` (set for the whole job): a runner has no licence to look for, so
Arnold doesn't, and renders with its watermark.

## 4. Using a pack it built

On a machine with Arnold and access to the private repository:

```bash
gh release download deps/usd-70c45e83b-76ce049f --repo olihey/usdcc-arnold --pattern 'usdplugin-arnold-*-macos-arm64-py313.zip' --dir /tmp/arnold-pack
```

```bash
unzip -o /tmp/arnold-pack/usdplugin-arnold-*-macos-arm64-py313.zip -d ~/deps/usd-onetbb
```

`~/deps/usd-onetbb` stands for the OpenUSD install usdcc is built against, so the pack lands in `<OpenUSD>/plugin/arnold`
with its `usd-plugins/arnold.json`, as `build_usd_plugin.py --install` puts it. Then Settings >
Renderers > Arnold > Arnold folder, and a restart. (Optional, later: `tools/fetch_usd.py
--local-packs` doing the same from `--zips`; `fetch_usd.py` today installs only the `standard` and
published `optional` sets.)

## 5. Open questions

| # | Question | Recommendation |
|---|---|---|
| 1 | The private repository's name and owner | **Decided:** `olihey/usdcc-arnold`, private, created |
| 2 | Where the SDK comes from in CI: release assets of the private repository, or Autodesk's own download for open-source CI (`forgithubci.solidangle.com`, user and password as secrets, as Gaffer's `installArnold.py` does) | Release assets now; ask Autodesk for the CI download at the same time as §6.3, and switch if they give it: then nothing of Autodesk's is stored by us |
| 3 | Whole SDKs or trimmed ones (§2) | **Decided:** trimmed, as archives; the full ones stay on your machine |
| 4 | Which Arnold the pin names | **Decided:** `version` 7.5.4.2, the SDKs CI builds with (2026-11-26). arnold-usd stays at its 7.5.4.0 tag, which has no newer one. usdcc then wants a 7.5.4.2 core or a later 7.5 |
| 5 | What starts a build | By hand. Later also from `olihey/usdcc`'s `deps-usd.yml` when an OpenUSD asset is published (a `repository_dispatch` with a token that may only start that workflow) |
| 6 | Keep packs for how long | All of them, as releases: an older usdcc tag's pins name an older pack, as for the public packs |
| 7 | Cost: private repositories pay for Actions minutes beyond the plan's allowance, and macOS and Windows minutes count several times a Linux minute | Small: the build takes about a minute plus fetching OpenUSD (238 MB) and the SDK. Check GitHub's current pricing before setting it up |
| 8 | Should the pack keep `licenses/usd-plugins/arnold/arnold-sdk/EULA.txt` | **Dropped (2026-11-28)**, with publishing: shipping the SDK's EULA suggests the SDK is in it. The pin has no `licenses` entry any more |

## 6. Licences (read 2026-11-26)

1. **arnold-usd** (`LICENSE.md`): Apache-2.0, plus RodeoFX's OpenWalter under a modified Apache
   licence. Building it and shipping the binaries is allowed; ship the whole `LICENSE.md` (the
   pack does), mark changed files (the patch), and use "Arnold" only to say what it works with.
2. **Arnold SDK `EULA.txt`** (in the SDK, 7.5.4.2 for macOS): Autodesk's Terms of Use apply; no
   "ray server" mode; the SDK may be distributed only as part of a "Developed Application", only
   to its licensees, under terms no less protective of Autodesk than the Terms of Use; renders
   have a watermark. usdcc's BSD-3-Clause isn't such terms, hence §1's first decision.
3. **Autodesk General Terms of Use** (autodesk.com, updated 2026-11-11): §8.1 no distributing
   any part of an Offering; §8.3 SDKs only for "internal business use" *unless the Special Terms
   say otherwise*, which the EULA does for Developed Applications; §13(b) Autodesk owns material
   "based on, derived from, or otherwise using" its APIs. That last clause, read literally,
   covers every plugin anyone builds, which the EULA's grant suggests isn't meant: it is the one
   thing to have Autodesk confirm before the pack is published (§7).
4. **Precedent:** Gaffer (BSD-3-Clause) builds its Arnold plugins in public CI from Autodesk's
   CI download and publishes them, without the core, for 7.4 and 7.5 (release 1.7.7.0).

Not legal advice: what is above is what the texts say, read by us.

**Published (2026-11-28).** The maintainer decided to publish the plugins before asking: the
EULA's grant for Developed Applications and Gaffer's releases weigh more than a literal reading
of §13(b). The question of point 3 is still worth Autodesk's written answer, and still goes to
them; a no takes the packs off the releases again and sets the pin back. What is published is
the four plugins and arnold-usd's `LICENSE.md`, built from Apache-2.0 source: no SDK file, no
header, not the SDK's `EULA.txt`.

## 7. Phases

1. **Set up. Done 2026-11-26:** the private repository with its README, and the three trimmed SDK
   archives in its `sdk` release (§2). Their SHA-256 go into `sdk.json` with phase 2.
2. **The workflow** (Claude). **Done 2026-11-26:** all three platforms build, hold no SDK file and
   pass the check, and their packs are in `olihey/usdcc-arnold`'s release
   `deps/usd-70c45e83b-76ce049f` (1.2 MB macOS, 1.7 MB Windows, 1.8 MB Linux). Since `e074fa3` each
   job's check also renders a frame with its pack; the first run with it
   ([45898950662](https://github.com/olihey/usdcc-arnold/actions/runs/45898950662), on `e074fa3`):

   | Platform | Picture | Mean | Render |
   |---|---|---|---|
   | Linux x64 (`ubuntu-24.04`) | 320×213 | 0.495 | 13.0 s |
   | Windows x64 (`windows-2022`) | 320×213 | 0.495 | 13.8 s |
   | macOS arm64 (`macos-15`) | 320×213 | 0.495 | 11.0 s |

   The same mean on all three, well above the 0.05 asked for: the same picture, not a black one.
   On a Mac the check can't be run against a local OpenUSD built with `tools/build_usd.py`: its
   `pxr` modules have an absolute rpath to that install first, so a copy of it, as the check
   wants, loads OpenUSD twice and stops at `TF_DEBUG_ENVIRONMENT_SYMBOL`. CI's asset is relocatable. Written: `arnold.yml`, `ci.py` (checks and unpacks the
   SDK, and refuses a pack holding any SDK file) and `sdk.json`, as §3, with one job per platform
   in Git Bash on Windows too. Before: `arnold.yml`, `README.md`, `sdk.json` as above, and in
   `olihey/usdcc` a line in [USD_PLUGINS.md](USD_PLUGINS.md) §4 pointing here. Done when a manual
   run builds and checks both packs and they are in the private release for the current OpenUSD
   asset.
3. **Try a pack from it** on the Mac. **Done 2026-11-26:** the macOS pack from the private release,
   unzipped over CI's OpenUSD asset (`tools/fetch_usd.py`) with usdcc built against that, renders
   in all six steps of `tests/renderer_viewport_check.py` (`RV_RENDERER=HdArnoldRendererPlugin`;
   first frame 2.8 s), the same pictures as the local build. Building usdcc against the CI asset
   took setting Python by hand then: its `pxrConfig.cmake` names the runner's Python. Since fixed
   in `FindUSD.cmake`, which finds this machine's ([MACOS.md](../MACOS.md) §3); and so is the stale `moc` output after
   Python was turned on in a build configured without it ([BUILD_OPTIONS.md](BUILD_OPTIONS.md) §10).
4. **Ask Autodesk** (you): the CI download (§5 item 2), and in the same message whether usdcc may
   publish hdArnold binaries, Apache-2.0, built against the SDK, without the core (§6.3).
5. **Publish.** *Planned as "only if Autodesk agrees in writing"; done 2026-11-28 on the
   maintainer's decision, before phase 4 (§6, "Published").* The pin stays in the `local` set,
   so `deps-usd-plugins.yml` still never builds it and no other pack is renamed, and says
   `"publish": true`: `tools/fetch_usd.py --optional` then wants its zip in `olihey/usdcc`'s
   OpenUSD asset release, as `release.yml` runs it, and `tools/deploy.py --pack-folders` writes
   it as a pack usdcc installs itself ([USD_PLUGINS.md](USD_PLUGINS.md) §10), whose description
   says it needs Arnold from Autodesk. Not as an archive to unpack over usdcc, nor a second disk
   image. After a change to the pin, its patch, `build_usd_plugin.py`, `usd_plugin_asset.py` or
   the OpenUSD pin:
   1. run `arnold.yml` here with the `olihey/usdcc` ref (`master`, once the change is merged);
   2. copy the three zips to the public release, by hand for now:
      `gh release download <tag> --repo olihey/usdcc-arnold --pattern '<the three names>'`, then
      `gh release upload <tag> <the zips> --repo olihey/usdcc`.

   Until they are there, the `release-packs` job of `deps-usd-plugins.yml` fails on `master`,
   from the merge that renamed the packs on, and `release.yml` fails at its start. Both name
   every zip that is missing (`tools/ci/missing_packs.py`, which also runs by hand). Once they
   are copied, run the failed job again.

   Still to do: the workflow's own last step doing 2 (a token that may only write releases of
   `olihey/usdcc`). Or, with Autodesk's CI download, the build moves into
   `deps-usd-plugins.yml` itself, as Gaffer's is.
6. **Linux x64** (2026-11-26): the pin lists it, `enableArnold()` loads `bin/libai.so`, and the
   workflow has an `ubuntu-24.04` job. **In usdcc (2026-11-27):** in an x86-64 Ubuntu 24.04 container
   on the Mac (Colima, Rosetta), usdcc built from `claude/packs-in-app` (`e074fa3`) against CI's
   Linux OpenUSD as `build.yml`'s Linux job sets it up, with the CI-built Linux pack over that
   OpenUSD and the trimmed SDK as the Arnold folder: "Arnold 7.5.4.2 from /arnold/bin/libai.so, with
   4 plugins", and all six steps of `tests/renderer_viewport_check.py` converge under Xvfb (first
   frame 1.8 s), the same picture as on macOS. `FindUSD.cmake` found the container's uv Python by
   itself, though the asset names `/opt/hostedtoolcache/…`. The container needed `python3-venv`
   (vcpkg's `libsystemd`), and GCC under Rosetta crashed twice (an LTO internal error in the
   Blender mesh tools, left out with `--without blender_mesh_tools`, and a segfault in Qt, fine on
   a retry with `VCPKG_MAX_CONCURRENCY=8`): emulation, not usdcc. Its first run failed the check: the plugins name `libai.so`, which
   has no SONAME, so the core loaded first didn't count. The pin's `preloaded` drops it from their
   `NEEDED`. Then `hdArnold` alone failed, missing `libusd_usdImaging.so` from its `NEEDED`
   (Ubuntu's `--as-needed`), which a Linux-only `-Wl,--no-as-needed` fixes ([USD_PLUGINS.md](USD_PLUGINS.md)
   §3, Arnold). The workflow prints what the plugins need after a failed Linux check.
7. **Later:** Windows arm64, if Autodesk ships an arm64 SDK.
