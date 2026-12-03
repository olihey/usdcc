# Performance baseline tools

The scripts behind [docs/PERFORMANCE_BASELINE.md](../../docs/PERFORMANCE_BASELINE.md).
Run them again after a performance change and compare with the tables there.

| Script | Runs in | What it does |
|---|---|---|
| `make_stages.py` | OpenUSD's Python | Writes the four test stages (about 220 MB) |
| `drive_app.py` | the app (`--script`) | Opens one stage and times the actions, one JSON per run |
| `run_baseline.py` | any Python 3.9+ | Starts the app per stage and run, takes the medians, writes a table |
| `sample_report.py` | any Python 3.9+ | Sums a macOS `sample` report by owner (usdcc, OpenUSD, Qt) and by usdcc frame |

On macOS, with a RelWithDebInfo build in `build/` and OpenUSD in `$USD` (a folder outside
the repository for the stages and results, here `$PERF`):

```bash
PYTHONPATH=$USD/lib/python3.13/site-packages python3 tools/perf/make_stages.py $PERF/stages
```

```bash
PXR_PLUGINPATH_NAME=$USD/plugin/usd python3 tools/perf/run_baseline.py --stages $PERF/stages --out $PERF/offscreen --runs 3 --platform offscreen
```

```bash
PXR_PLUGINPATH_NAME=$USD/plugin/usd python3 tools/perf/run_baseline.py --stages $PERF/stages --out $PERF/cocoa --runs 3 --platform cocoa
```

```bash
PXR_PLUGINPATH_NAME=$USD/plugin/usd python3 tools/perf/run_baseline.py --stages $PERF/stages --out $PERF/profile --runs 1 --only deep_100k --profile "select all (Selection > All)"
```

```bash
python3 tools/perf/sample_report.py --skip-idle $PERF/profile/*.sample.txt
```

- `offscreen` has no viewport frames (Hydra needs a real window); `cocoa` opens the
  window on screen for a few minutes per stage, so leave the machine alone meanwhile.
- The app runs with the test profile `perf-baseline`, whose data folders under
  `~/.qttest` are wiped before each run; your own session and settings aren't touched.
- On screen, Select All on `instancing` hung for many minutes until #212 was fixed;
  `--skip` leaves actions out (the undo on `instancing` is still slow on screen, #221).
  Check that the window really draws: a run whose "select one prim" takes a few ms on
  screen drew nothing (a covered or hidden window gets no frames). `--summarize`
  takes the medians of the run files already in `--out` without running anything, for
  a matrix that was stopped part way.
- Any action can be skipped (names as the tables show them, separated by `|`). A skipped
  action has no row; with `save (File > Save Stage)` skipped, the run's copy of the stage is
  closed unsaved at the end, so the app quits without asking about it.
- `--profile` takes action names exactly as the tables show them, separated by `|`.
  Each runs under `sample` at 1 ms, which slows it a little, so take timings from runs
  without it. `PERF_SAMPLE_SECONDS` (30) and `PERF_SAMPLE_MS` (1) set how long and how
  often it samples.
