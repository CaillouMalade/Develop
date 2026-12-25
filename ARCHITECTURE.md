# Architecture

A map for finding code and the rules that cross module boundaries. It does not
repeat [`dev-doc/`](dev-doc/README.md), which explains each subsystem, or
[AGENTS.md](AGENTS.md), which has the build, test and style rules.

Develop is darktable with a different workspace. The processing engine, module
API and library format come from upstream; Develop adds the Studio interface,
culling, delivery tracking, six processing modules and a signed updater.

## Where to look

| To change | Start in | Read first |
|---|---|---|
| Startup, command-line options | `src/main.c`, `src/common/darktable.c` | |
| Headless export | `src/cli/main.c` | |
| Studio window, browser, tools | `src/gui/studio*.c`, `src/gui/studio_private.h` | [Studio.md](dev-doc/develop/Studio.md), [Editor.md](dev-doc/develop/Editor.md) |
| Culling | `src/gui/cull.c` | [Studio.md](dev-doc/develop/Studio.md) |
| Studio styling | `data/themes/chunk-studio.css` | [Studio.md](dev-doc/develop/Studio.md) |
| Original panel workspace | `src/gui/workspace.c`, `src/libs/tools/workflow.c` | [Workspace.md](dev-doc/develop/Workspace.md) |
| Darkroom and other views | `src/views/` | [GUI.md](dev-doc/GUI.md) |
| Side panels, import, export | `src/libs/` | [GUI.md](dev-doc/GUI.md) |
| Sliders and comboboxes | `src/bauhaus/` | [sliders.md](dev-doc/sliders.md) |
| Shortcuts | `src/gui/accelerators.c` | [Shortcuts.md](dev-doc/Shortcuts.md) |
| A processing module | `src/iop/<name>.c`, `data/kernels/` | [IOP_Module_API.md](dev-doc/IOP_Module_API.md) |
| Module order | `src/common/iop_order.c` | [New_Module_Guide.md](dev-doc/New_Module_Guide.md) |
| Pipeline, cache, tiling | `src/develop/pixelpipe_hb.c`, `pixelpipe_cache.c`, `tiling.c` | [pixelpipe_architecture.md](dev-doc/pixelpipe_architecture.md) |
| Masks and blending | `src/develop/blend.c`, `src/develop/masks/` | [masks_data_model.md](dev-doc/masks_data_model.md) |
| OpenCL devices and kernels | `src/common/opencl.c`, `data/kernels/programs.conf` | |
| RAW and image loading | `src/imageio/imageio.c`, `imageio_rawspeed.cc`, `imageio_libraw.c` | |
| Thumbnails and decoded images | `src/common/mipmap_cache.c` | |
| Export formats and targets | `src/imageio/format/`, `src/imageio/storage/` | |
| Delivery receipts | `src/common/delivery.c` | [Workspace.md](dev-doc/develop/Workspace.md) |
| Library queries | `src/common/<domain>.c` | [Catalog_Access.md](dev-doc/Catalog_Access.md) |
| Schema and migrations | `src/common/database.c` | [Catalog_Access.md](dev-doc/Catalog_Access.md) |
| XMP and EXIF | `src/common/exif.cc` | |
| Preferences | `data/darktableconfig.xml.in`, `src/control/conf.c` | |
| Background jobs | `src/control/jobs.c`, `src/control/jobs/` | [GUI_Threading.md](dev-doc/GUI_Threading.md) |
| AI, MCP server | `src/ai/`, `src/common/ai/`, `src/mcp/` | [AI.md](dev-doc/AI.md), [MCP](src/mcp/README.md) |
| Updater | `src/common/update.c`, `src/gui/update.c`, `src/win/develop-update.c`, `src/osx/update.m` | [Updates.md](dev-doc/develop/Updates.md) |
| Packages | `packaging/windows/`, `packaging/macosx/` | [Source.md](dev-doc/develop/Source.md) |
| Releases | `tools/release/`, `.github/workflows/develop-release.yml` | [Release.md](dev-doc/develop/Release.md) |

`src/external/` holds vendored code and git submodules, and
`src/tests/integration/` is a submodule. The pre-commit hook blocks changes to
five of the submodules.

## Module boundaries

- **`src/common/` owns the library.** New code elsewhere calls a
  `dt_<domain>_*` function there instead of preparing SQL. Some older views,
  panels and Studio files still query directly.
- **`src/develop/` owns the pipeline.** Modules in `src/iop/` are plugins that
  implement the callbacks in `src/iop/iop_api.h`.
- **Studio is a shell, not a second editor.** The darkroom still owns
  processing and history. Studio controls drive the native module widgets, so
  fix processing in the module, not in `src/gui/`.
- **`src/gui/studio_private.h` is not private to Studio.** Many modules, panels
  and dialogs use its widget helpers, so a change there reaches well beyond
  `src/gui/studio*.c`.
- **`src/imageio/storage/` owns writing exports.** `disk.c` protects originals
  and existing files. Export jobs run in `src/control/jobs/control_jobs.c`, and
  `delivery.c` records the results.
- **GTK runs on the main thread only.** Pipeline callbacks may run on workers.
  They share `gui_data` under the module's GUI lock and pass GUI updates to
  the main thread.

## From RAW file to pixels

1. `dt_imageio_open()` picks a loader from the file's magic bytes. RawSpeed
   handles most RAW files and can fall back to LibRaw. CR3 and X3F go straight
   to LibRaw.
2. The mipmap cache keeps the result: `DT_MIPMAP_FULL` for the full and export
   pipes, and the smaller float `DT_MIPMAP_F` for the preview pipe.
3. The pipe commits every module's defaults, then replays the history on top.
4. It asks each module, last to first, which input area it needs, then
   processes first to last and reuses cached results.

All five order tables in `iop_order.c` keep this backbone:
`rawprepare`, `temperature`, `highlights`, `demosaic`, `colorin`, `colorout`,
`gamma`. For a RAW file, modules before `demosaic` work on sensor data, not RGB
pixels.

### Rules the pipeline depends on

- **Order is saved with edits.** Changing an existing position changes old
  photos. A new module goes in every table and in the upgrade path that
  `dt_ioppr_get_iop_order_list()` calls,
  `dt_ioppr_migrate_legacy_iop_order_list()`.
- **Parameters are a file format.** A changed `params_t` needs a new version
  and `legacy_params()`, and old edits must render the same.
- **`commit_params()` does not run in pipe order.** History replays in edit
  order, so a module cannot assume an earlier one has already committed.
- **The cache only knows what is in its key**, chiefly the image ID, color
  profiles, parameters, pipe type and region. A module that reads anything
  else, such as a preference or an external file, must invalidate the cache
  itself. See
  [what the key does not cover](dev-doc/pixelpipe_architecture.md#what-the-cache-key-does-not-cover).
- **Scale spatial sizes** by `roi_out->scale / piece->iscale`, or zoomed views
  and exports will not match.
- **Ask for `output_colorspace()`.** `colorin` outputs the working RGB profile
  for new edits and Lab for migrated ones.

### GPU path

- If a module fails on the GPU, that module runs on the CPU instead. Errors
  that surface later restart the whole pipe without OpenCL, and the fifth
  disables OpenCL for the session.
- The fallback works only because `process_cl()` never modifies its input.
- Images that do not fit on the device are tiled or processed on the CPU, so
  `tiling_callback()` must report real memory use.
- Of the modules Develop adds, only `develophdr` has `process_cl()`.
  `developcolor`, `developcurve`, `developdetail`, `developlayer` and
  `developlevels` run on the CPU. A GPU version must match the CPU output.

## Updater

The updater is built only on Windows and macOS, and only when CMake is given
both a version and a public key. `HAVE_DEVELOP_UPDATES` guards its callers.

1. `src/gui/update.c` owns the Studio toolbar button and the prompts. Network
   and disk work runs in a worker thread.
2. `src/common/update.c` fetches `latest.json` and its signature from GitHub
   Releases, checks the Ed25519 signature and then the manifest. When the user
   clicks, it downloads the package, checks its size and SHA-256, and unpacks
   it beside the installation.
3. After Develop has shut down, `src/main.c` starts the separate
   `develop-update` helper. It replaces the application, keeps the previous
   one as a backup and restores it if replacement or launch fails.

The helper replaces the whole application folder, so nothing the user owns may
live there. Restoring the application does not undo a library migration.

`tools/release/develop.py` writes the manifest that `src/common/update.c` reads.
Released copies parse it strictly, so a changed schema or asset name would lock
them out of updates.

## Where data lives

| Data | Location |
|---|---|
| Images, history, masks, ratings | `library.db` |
| Tag names, styles, presets | `data.db` |
| Preferences, delivery receipts | the config directory (`Develop`, not `darktable`) |
| Edits beside the photo | XMP sidecar, when enabled (off by default) |
| Raster mask pixels | `.dtdata`, see [dtdata_sidecar.md](dev-doc/dtdata_sidecar.md) |

Ratings and flags are also held in the image cache. Code that writes the
database directly must refresh that cache or say who does.
