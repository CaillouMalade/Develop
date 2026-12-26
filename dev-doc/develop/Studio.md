# Develop continuous workspace

**Revision 1.2, December 2026.** See the [editor guide](Editor.md) for the
changes since Studio 1.1 on Windows and Apple Silicon. [Source provenance](Source.md)
records the build and upstream notices. [Full workspace](Workspace.md)
covers the original panels, sidecars and delivery semantics.

## Baselines and design decisions

- The processing baseline is darktable `1b034ac3c69b11b26a46eae5761d27984bb4c652`.
  The previous local Develop revision was `42273a32f7a118c565d86460c29ecf83bc27f948`.
  The prior private preview used source snapshot `7436eb67` with disk-image
  packaging at `fea93f38`. Snapshot hashes and development hashes belong to
  separate histories.
- The shipped disk image contained the Develop theme, the original base CSS,
  the Develop module group and the left processing panel preference. Its
  Windows counterpart still showed the old mode links, large toolbar, stacked
  modules and bottom strip. Changing those defaults alone left two distinct
  browsing and editing surfaces.
- The new [shell](../../src/gui/studio.c) keeps one browser and one set of
  controls around the real canvas. Darkroom still owns the processing and
  history lifecycle. The initial empty screen needs no image. Selecting a
  thumbnail, opening a populated collection or finishing an import can present
  an editable image directly. Cull is a temporary review of the collection.
  **Done** returns to its current image. Both individual and paired review
  remain available. Neither was selected as the only way to cull.
- The working choice at 1440 by 900 is a 326-pixel inspector, a 185-pixel
  browser and a 56-pixel command row, in logical units. The viewer can grow
  independently. Automatic browser placement uses a strip when less than 490
  logical pixels would remain for the viewer and browser. Right-click the
  placement icon to choose Automatic, Right or Bottom. During a search, a
  change of orientation waits until the entry can keep its focus.
- [Icons](../../src/gui/studio_icons.c) are drawn locally. The
  [structural stylesheet](../../data/themes/chunk-studio.css) loads separately
  from the selected base theme. A missing or invalid file produces a visible
  installation warning. The browser, tabs and captions do not depend on the
  preview's module group, hidden panels or collapse state. A custom base theme
  can still affect the image surround and scopes.

### Revision 1.1

The first review after moving to the continuous editor exposed three remaining
problems in everyday use. A focus outline could look like an included image,
some reset values appeared modified, and fitted Cull previews lost fine detail.

- [Import](../../src/gui/studio_import.c) now shows a focus outline around
  the filename. A check marks inclusion. In a multi-selection the
  [browser](../../src/gui/studio_browser.c) marks every member with a check
  and gives the primary image a white border.
- [Numeric fields](../../src/gui/studio_tools.c) mark deviations from native
  reset values. Kelvin and tint use native slider precision so conversion
  rounding alone does not make a new photograph look edited.
- At Fit, [Cull](../../src/gui/cull.c) requests one larger level up to
  `DT_MIPMAP_5` and uses a high-quality filter when reducing it.
  [Surface conversion](../../src/views/view.c) still uses the normal color
  management path. Aligning the origin to physical pixels avoids resampling
  the fitted preview twice. Only two inspection surfaces are retained, each
  limited to 3072 pixels on its longest side. Display profile, scale, focus
  peaking and matching thumbnail changes invalidate or replace them.
- Timed switches between 24 MP generated files also exposed a period when
  the old image or a blank canvas remained visible. While the selected RAW
  renders, a temporary overlay draws only a cached image for the requested
  ID. It probes memory without waiting or starting another render. It can
  use the browser tile or matching preview frame. The overlay is bounded to
  1536 pixels on its longest side and clears when the viewer publishes the
  requested frame. With no cached image the viewer can remain empty until
  pixels arrive. The preview is for orientation. Confirm detail and color
  on the processed image.

## Using the workspace

1. **Import** opens the [source and destination sheet](../../src/gui/studio_import.c).
   Choose the card folder, check the destination, select thumbnails and review
   the count. The [import module](../../src/libs/import.c) retains the separate
   choice to register files in place. Recent imports use the existing recorded
   batches. The empty library, folders, smart albums and filters share the
   Library tab.
2. Click once to make an image primary. Click within a selection to change
   the primary. Ctrl-click toggles selection and Shift-click selects a visible
   range. The [browser](../../src/gui/studio_browser.c) excludes hidden rows
   from ranges and delivery targets. A zero-result search offers a way to
   clear it. A missing original displays its name and a retry action.
3. **Cull** starts in a grid. Use G to inspect an image and the comparison
   control for a pair. Left and Right move through members. Up and Down move
   between groups. Choose advancement after rating, color tagging, both or
   neither. The [review panel](../../src/gui/cull.c) shows exact rating
   counts, unrated and untagged filters and color tags. Review marks apply
   to its current image. Ordinary browser marks target the indicated thumbnail
   even when its full render is pending.
4. Edit a value directly. Enter accepts, Escape cancels and leaving the field
   commits to the image that owned it. Up and Down step the value. Scroll
   over a slider track to step it, or hold Alt to scroll the panel. Hold Shift
   while dragging for precision. Changing the modifier changes only subsequent
   movement. Double-click a track to reset it. Section reset affects its
   mapped controls. Toolbar Reset offers a reset of visible adjustments.
   Pin sections above the scrolling stack and use the section menu to reorder.
5. **Before** compares against the initial processed image. Right-click it for
   split, full, side-by-side and orientation controls. The split line is
   draggable. [Snapshots](../../src/libs/snapshots.c) supply the reference.
   **Copy** opens the [adjustment picker](../../src/gui/hist_dialog.c).
   Apply uses selected destinations and excludes the source. The unit of
   transfer is an operation and its instance. One undo can reverse a batch.
6. **Export** shows target count, destination, naming, conflict policy, format,
   quality, dimensions, profile and a summary in the left panel. Use the
   current settings or checked recipes. A single proportional dimension
   leaves the other on Auto. The name preview is an example for the active
   image, subject to the conflict policy at write time. The [export module](../../src/libs/export.c)
   retains advanced controls. The [disk backend](../../src/imageio/storage/disk.c)
   still owns file protection and the [job layer](../../src/control/jobs/control_jobs.c)
   records written, skipped and failed results.

### Windows keyboard defaults

| Input | Action |
| --- | --- |
| G / Ctrl+B | Switch viewer and grid / show or hide browser |
| Left or Right at Fit / Space or Backspace | Previous or next at Fit / next or previous image |
| Ctrl+Left or Ctrl+Right | Move within the selected set |
| Period / comma | 100% / Fit in the editor, 2x / Fit in Cull |
| Drag the enlarged image / arrows when zoomed | Pan the image |
| 0 through 5 / R | Star rating / reject |
| F1 through F5 | Red, yellow, green, blue, purple |
| C / Y / Shift+Y | Crop / before and after / change comparison mode |
| Ctrl+C or Ctrl+V | Copy or apply adjustments |
| Ctrl+Shift+C or Ctrl+Shift+V | Choose what to copy or apply |
| Ctrl+Z / Ctrl+Y | Undo / redo |
| Ctrl+Shift+E | Review export options |

These are defaults in the [action system](../../src/gui/accelerators.c).
Use **Settings > Preferences and shortcuts** to change bindings. Text entry,
direct pointer gestures and some modal controls have local handling. Physical
Mac key translation and exhaustive remappability are unverified.

## Mapping and limits

The [section table and row bindings](../../src/gui/studio_tools.c) target
the base instance through the native action widgets. They translate displayed
values and obey native sensitivity. The full tool remains available for
other parameters and instances. A disabled native control stays read-only.
The [context controls](../../src/gui/studio_context.c) expose common image
gestures without embedding a second copy of the processing module.

| Section or cursor | Darktable operation or source | Interpretation |
| --- | --- | --- |
| White balance | `temperature/temperature`, `temperature/tint`, As Shot and neutral picker | Kelvin and a zero-centered tint display. Display tint = 100 times (1 minus the native factor). Positive is toward magenta. When calibration owns the illuminant, use `channelmixerrgb`. |
| Exposure | `exposure/exposure` | EV |
| Contrast, brightness, saturation | `colorbalancergb` contrast, global brilliance and global saturation | Brightness is a perceptual control. |
| Highlight, shadow, white, black | `toneequal` bands -2, -4, -1 and -5 EV, respectively | Proxies in the tone equalizer. Band overlap and masking affect the result. |
| Clarity, structure | `contrastntexture` medium details and fine details | Separate detail bands |
| Color balance | `colorbalancergb` global vibrance and global chroma | Base instance |
| Color editor, levels, curve | `developcolor`, `developlevels`, `developcurve` | Inline ranges, channel endpoints and curves. The original `colorequal`, `rgblevels` and `rgbcurve` tools remain separate. |
| Calibration, local contrast, dehaze | `channelmixerrgb`, `bilat`, `hazeremoval` | Full native editors |
| Shape | `crop`, `flip`, `ashift`, `lens`, `cacorrectrgb`, `liquify` | In-place crop handles, pixel bounds, ratio and guides. Rotation, flip, perspective and lens settings expand inline. |
| Style | `sigmoid`, `colorin`, `grain/strength`, `vignette`, `monochrome`, `lut3d` | These use the original profiles and tone mapping. |
| Retouch | `retouch`, `diffuse`, `spots` | Heal or Clone with brush, circle, ellipse or path. Size, hardness and shape opacity use existing masks. Advanced opens the complete tool. |
| Refine | `developenhance`, `developdetail`, `sharpen`, `denoiseprofile`, `defringe`, `hotpixels`, `demosaic`, `colorout` | Manual sharpening and noise controls share a processing operation. The original unsharp mask and profiled denoise remain available. |
| Local adjustments | `developlayer`, [cursor actions](../../src/libs/tools/cursors.c) and darktable masks | Click + to select a new empty layer. Paint or choose Fill to apply the adjustments. Object selection requires the backend and a compatible model. |
| View and navigation | [Darkroom](../../src/views/darkroom.c), [navigation](../../src/libs/navigation.c), [thumbnail actions](../../src/dtgtk/thumbtable.c) | The active editor handles zoom and pan. A pending switch blocks writes to the outgoing editor. The durable edit history survives navigation. The transient undo stack remains image-local. |

These mappings represent photographic intent. The reference products use
different color and tone algorithms. There is no Capture One adjustment
importer, universal adjustment layer, general per-slider paste or equivalent
Auto Adjust command. Subject and sky masks are only as good as the installed
model. Advanced editors
and system choosers retain some native GTK and darktable conventions.

## Profile compatibility and reversal

The keys in [the defaults file](../../data/darktableconfig.xml.in) live
alongside existing preferences. The layout format `ui_last/develop_sections_v1`
stores stable section IDs, expansion, pin state and order. The scope, browser
position and before mode are separate. The old panel preferences remain
available to the full workspace. Revision 1.2 adds five new operation IDs to
the processing order and upgrades perspective parameters. Existing IDs,
database schema and sidecar format are unchanged. [Check downgrade limits](Editor.md#compatibility).

The preview saved all default hotkeys, which could replace the new defaults
on the next launch. Version 1 in the [shortcut loader](../../src/gui/accelerators.c)
recognizes only the exact preview G and Ctrl+B defaults and their disabled
forms on normal startup with default bindings enabled. Other assignments
and later shortcut imports keep their normal semantics. The old album
inspector's comma and period live in lighttable. The viewer routes the
corresponding zoom commands to the active culling preview during review.
The previous guide and assessment actions remain individually assignable.

Choose **Settings > Show full workspace** to restore the original panels.
Use **Workspace** in that toolbar to return. For a one-run fallback start
with `--conf ui_last/develop_workspace=false`. Reverting the shell source
requires reverting its integration and resources as a unit. Keep the
release-specific packaging workflow on the private branch. Do not copy
an older configuration or a test database over a working profile.

## Verification

Windows UCRT64 Release, GTK 3, four processing threads for GUI exercises,
disposable profiles and generated data only. The GTK driver sends mouse and
keyboard events inside its own process and captures the rendered application
windows. It does not operate another application or drive system input.
See [the test commands](Source.md#desktop-validation).

| Check | Observed on Windows |
| --- | --- |
| Shipped and upgraded state | Captured the prior Windows preview and the new workspace at 1440 by 900 with the same generated scene. Separate upgrades reopened photo 3 of 10 at +0.60 EV. A custom gray base theme, panel preference and F8 binding survived. G, Ctrl+B, period and comma worked after migration. |
| Editing | Single click, typed exposure followed by navigation, rapid A-B-A, undo, redo, section pinning, precision changes during a drag, reset, entry cancellation, search focus, rating during navigation, empty filters, disabled native white balance and offline retry. A color check on the generated scene confirmed increasing Kelvin warmed it and positive Tint reduced green. |
| Import | At 96 and 192 DPI the grid and list kept the same dialog bounds when switching. Excluding the first thumbnail copied nine of ten generated images and preserved their contents. |
| Shape and retouch | Crop handles, ratio and dimensions, Heal and Clone controls, brush stroke and undo, neutral picker and return to editing. |
| Review and clipboard | Ten images including a matching triplet grouped into eight sets. Verified individual and pair inspection, advancement with filtering, separate viewer and cull zoom, and exit during review. Selective exposure transfer to two destinations preserved the source and unrelated images. Undo and redo covered both destinations. |
| Export | Tested the current settings and recipe UI, validation of invalid dimensions, proportional naming preview, two selected JPEG outputs (frames 1 and 3 in the pointer test), protected existing files, failure and retry. Repeated at 96 and 192 DPI. The driver compares source and imported file hashes. |
| Scale and navigation | Tested the right browser and bottom strip, 1024 by 720, 1280 by 800, 1440 by 900, 1600 by 686 and GTK scale factors 1 and 2. The 1600 by 686 reference shows a roughly 828 by 553 photograph. The measured Develop fit was about 832 by 555. |
| Input latency | A separate 40-switch warm run alternated thumbnail clicks and keys among five generated PNGs (512 by 341 and 1536 by 1024). In the final release build, median dispatch took 2.87 ms. Controls were ready in 88 ms median and 164 ms p95. The first GTK after-paint with the matching valid image pipe took 157 ms median and 268 ms p95. |
| Larger collection | The full-workspace regression exercised 500 generated frames. Import took 1.68 s and grouping took 12.76 s in the final release run. |
| Resources | [Windows](../../packaging/windows/develop_portable.py) and [Mac](../../packaging/macosx/develop_bundle.py) checks require both styles and both identity assets. The [smoke driver](../../src/tests/develop_smoke.py) compares installed resources and defaults to source. Nine deliberately missing, altered or duplicate cases were rejected. A normal Windows executable launch confirmed the base and structural styles, toolbar, Adjust tab, viewer and right browser after processing the generated input. |
| Build and units | The Windows production build completed with AI and OpenCL compiled in. Of 44 CTest entries, 23 passed directly, including the OpenCL color-input test. One skipped for missing optional Spektra film data. Another 20 passed using temporary test-only UCRT entry point and local symbol compatibility adjustments. The unmodified upstream all-tests Windows build still has those conflicts. The application sources used no such workarounds. |

A repeat at 1440 by 900 with the final production plugins reproduced the
first launch, browser grid, unedited image, adjusted image and split view
captures byte for byte. The Library tab shows the time of the new import.

### Timing and platform limits

A separate instrumented run alternated 20 clicks and keystrokes across
three generated 6000 by 4000 Bayer DNGs of different brightness. Input
dispatch, preview mapping, ready controls and the first frame after the
temporary preview disappeared were measured against a monotonic clock.
A separate eight-switch check sampled the center third of each rendered
preview and final image. Each preview was closest to the correct image
by mean green-channel value, within one level of its own processed result
on these fixtures. This is an identity check on known test patterns.
It makes no claim about color equivalence or physical display latency.

In the final release build, 20 warm switches measured 13 ms median to the
first GTK after-paint with the requested preview mapped, 120 ms to ready
controls and 948 ms to the processed image with the overlay gone. The
corresponding 95th percentiles were 14, 167 and 985 ms. Before this
change, a separate run captured the outgoing image at 80 ms and a blank
viewer with two progress messages at 560 ms. A hidden browser with no
cached pixels now shows a neutral canvas and a single status until a frame
arrives.

In a separate profile, 32 rapid changes about 65 ms apart ended on the
intended frame. A rating immediately after Right affected its destination.
Two exposure entries during rendering, followed by undo, redo and a return
to all three images, left exposure at +0.70, +0.35 and +0.45 EV in order.
The grid test initially showed the outgoing filename after the new preview
appeared. Retesting confirmed the requested filename on the initial click,
before the editor finished switching, and after returning from the grid.

The first instrumented process after relinking reached the main loop in
92.01 s. The trace covered 165 plugin loads with about four seconds of
process CPU time. A repeat launch took 2.96 s. This measures startup on the
test machine and does not identify the cause of the cold delay.

GTK's [Quartz screen](https://github.com/GNOME/gtk/blob/gtk-3-24/gdk/quartz/gdkscreen-quartz.c#L66-L84)
uses a different logical DPI from typical Windows settings.
[Point conversion](https://github.com/GNOME/gtk/blob/gtk-3-24/gtk/gtkcssdimensionvalue.c#L108-L113)
uses the [inherited GTK DPI](https://github.com/GNOME/gtk/blob/gtk-3-24/gtk/gtkcssstylepropertyimpl.c#L999-L1007).
Only the editor and its associated dialogs override that value to match the
tool sizing. In a Windows GTK test at 72 DPI the rendered "Brightness" label
changed from 45 by 14 to 64 by 19 pixels and the value "6503" from 20 by 14
to 28 by 19. Those measurements do not substitute for testing on Quartz.

Both the shipped Windows preview and the redesign reported GDK monitor
warnings on the test host. With no monitor profile reported, tests used
sRGB fallback and CPU rendering except for the dedicated OpenCL test.
No physical keyboard, calibrated display, real memory card or camera files
were tested. No conclusion about
Mac interaction speed, native menu behavior, display scaling or signed
distribution follows from the Windows run.

The previous disk image was inspected on Windows, including its resource tree
and effective shipped defaults. Its contents do not establish what a Mac
window displayed. The [manual disk-image job](mac-build.yml) remains available
for a later build. No replacement package was created for this review.

## Desktop references

Reviewed in December 2026. The following public Capture One references guided
workflow and visual comparisons. Images stay with the publisher. Measured
proportions and tool mappings above are Develop design choices.

- [Interface overview](https://support.captureone.com/hc/en-us/articles/360002468797-User-interface-overview),
  [Mac viewer](https://support.captureone.com/hc/article_attachments/7614306972573),
  [browser modes](https://support.captureone.com/hc/en-us/articles/360002469797-The-Browser-modes)
  and [primary selection](https://support.captureone.com/hc/en-us/articles/360002485998-Selecting-and-deselecting-the-primary-variant)
  informed the viewer, browser placement and primary selection. The overview
  includes older desktop layouts.
- [Assisted Review](https://support.captureone.com/hc/en-us/articles/35841394167837-Assisted-Review-Beta),
  [16.9 release notes](https://support.captureone.com/hc/en-us/articles/39723944605725-Capture-One-16-9-release-notes),
  [tool details](https://support.captureone.com/hc/article_attachments/40263842964637)
  and [retouch tutorial](https://support.captureone.com/hc/en-us/articles/39849323415453-Skin-Tone-Retouching)
  provided newer Mac desktop examples for icon weight, tabs, sections and value fields.
- [Tool organization](https://support.captureone.com/hc/en-us/articles/360002491618-Customizing-user-interface),
  [cursor tools](https://support.captureone.com/hc/en-us/articles/360002477037-Cursor-Tools),
  [Kelvin and Tint](https://support.captureone.com/hc/en-us/articles/360002596458-Adjusting-Kelvin-and-Tint-sliders)
  and [crop](https://support.captureone.com/hc/en-us/articles/360002582997-The-Crop-Tool)
  informed the editor controls.
- [Workspace layouts](https://support.captureone.com/hc/en-us/articles/360002470117-Workspace-layouts),
  [before and after](https://support.captureone.com/hc/en-us/articles/360008828758-Comparing-images-with-the-Before-After-feature),
  [copy and apply](https://support.captureone.com/hc/en-us/articles/360002401957-Copy-and-Apply-adjustments-and-layers)
  and [culling](https://support.captureone.com/hc/en-us/articles/7185822431645-Culling-images)
  informed shortcuts and review. The [published keyboard table](https://support.captureone.com/hc/en-us/articles/360003399778-What-are-the-hotkeys-in-Capture-One)
  describes Capture One 20. Current factory bindings can differ by version,
  platform and keyboard layout.
- [Import](https://support.captureone.com/hc/en-us/articles/360002492617-Importing-images-into-a-Catalog),
  [export](https://support.captureone.com/hc/en-us/articles/4403021653649-Export-overview)
  and [recipes](https://support.captureone.com/hc/en-us/articles/360021057158-Export-Recipes)
  informed the dialog hierarchy and destination review.
