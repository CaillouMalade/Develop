# Develop preview and full workspace

The [continuous workspace](Studio.md) is now the default. This page documents
the shipped preview and the panels available through **Settings > Show full
workspace**. See the [Studio editor](Editor.md) for the new adjustment
controls, layer masks and upgrade limits. The import and delivery notes still apply.

This is a preview for test images. Work with disposable copies and a fresh Develop profile.
Keep a separate backup of source files and the profile. A ZIP contains the application,
not an image library. On Windows open `Develop/bin/Develop.exe` after extracting the entire
archive. The Apple Silicon build requires macOS 15 or later. It has an ad-hoc signature
and has not been notarized. See [build provenance](Source.md).

The first launch can take over a minute on Windows while the application
loads processing and storage plugins. The startup panel shows the current stage.
The splash screen preference controls whether it appears.

## From card to delivery

1. In **Library**, choose **Import**. Select a card folder in Places or add it with
   the plus button. Choose **Import to**, review the selected count and use **Copy &
   import**. Default naming preserves the filename. Expand **Subfolder and naming**
   for patterns. A different file with the same destination name gets a suffix.
   Long paths show the destination end. Hover over the entry for the full path.
   The copy operation compares the bytes it read with the closed output. Check the
   result before relying on that copy. It is not a backup or an eject guarantee.
2. **Last import** opens just the new members of that batch. **Recent imports** lists
   the last twelve nonempty batches in this library. Select **Cull** to group the
   current collection by visual similarity. Ratings and colors wait for grouping to
   finish. Lower **Similarity** for larger groups. Choose single image or side by side.
   In a pair, the outline identifies the photo receiving a rating or color. The
   first photo in the group anchors the comparison. Choose **Pin reference** to
   keep another frame on the left as you move through that group. **Clear pin**
   restores the first frame. The strip selects another frame. **Inspect** shows
   both previews at Fit, 2x or 4x. Drag a magnified preview to pan both views.
   Use Edit at 100% to judge full-resolution detail. Advance manually, after
   a rating, after a color, or after either.
3. Open **Edit** on the active image. The left panel starts with quick adjustments.
   Click a heading to fold it, or use its arrow to open the full processing tool.
   Use the group menu to duplicate a layout and change its contents. The search
   field reaches tools outside these groups. **Filters** swaps the cursor tools
   for the filmstrip filters. **Cursor tools** brings them back.
4. For a local change, choose **New local adjustment**, then exposure, color balance,
   tone equalizer or color editor. Draw a brush, gradient or ellipse on that instance.
   A shape on an existing focused tool limits that tool's existing adjustment.
   For object selection, enable AI and install a compatible object model in
   Preferences first. Weights are separate from the application. With sidecar
   writing off, new object selections become paths. Retaining editable pixel
   objects needs sidecar writing and the companion mask data.
5. **Before / after** compares with the initial processed image. Use **Split** to
   change the layout. **Copy...** takes adjustments from one image. Select the tool
   instances to transfer and check the processing order option separately. Select
   destinations, review the count and choose **Apply**. An empty or canceled
   selection keeps the previous clipboard.
6. In **Library**, **Green queue** opens green images with incomplete delivery.
   **New album...** combines label, minimum stars and delivery status. Include
   the current Collections rules to restrict it further. Temporary top-bar filters
   are separate. The resulting smart album is also a Collections preset. Use the
   Collections preset menu to manage it. **Green - never exported** is narrower
   than the queue once any output has succeeded.
7. **Export (count)** opens the output options. Use files on disk for delivery
   tracking. When the window is narrow, **Filters and sort** opens the same
   controls that appear across the top at larger widths. A saved export preset
   is a recipe. Select the recipes to run, then
   start batch export. If only one recipe failed, correct the cause and use
   **Export pending** with the same checked recipes. A current, successfully
   written recipe is skipped by this retry. The normal export action still
   requests another export. Select one image and click the status under Smart
   albums to open **Export details**. You can select and copy the error, time
   and recorded output paths. If a retry fails, the last written path refers
   to the earlier output.

### Choosing an export destination

Use a separate output folder and leave **Unique filename** selected to keep
both outputs on a conflict. **Overwrite** can replace a previous render.
If Develop reports a protected output, choose a different name or folder.
The **Copy** format saves an original and a companion XMP in the output
folder. It needs two unused names even when automatic sidecar writing is off.
This option does not create a complete backup of a library or its mask data.

## Keyboard reference

These are Develop defaults for fresh profiles. Existing bindings take precedence.
Use Preferences > Shortcuts to search actions, resolve conflicts, or import and
export a set. Physical keyboard layout and platform modifier translation matter.
The checks below used Windows. macOS keyboard behavior still needs interactive validation.

| Key | Context and action |
| --- | --- |
| D / Shift+L | Edit / Library |
| C | Group by similarity in Library, crop in Edit |
| Left / Right | Previous or next frame in Cull |
| Up / Down | Move between groups in Cull |
| 0 through 5 / R | Rating / reject |
| F1 through F5 | Red, yellow, green, blue, purple |
| Escape | Leave Cull |
| Comma / period | Fit / 2x previews in Cull, Fit / 100% in Edit |
| Alt+arrow | Pan magnified Cull previews together |
| K / B / L | Geometry / mask brush / linear gradient |
| M / Q | Toggle drawn masks / focus peaking |
| O / Shift+O | Output / RAW clipping warnings |
| Y / Shift+Y / hold Alt+Y | Compare / change layout / momentarily show original |
| Ctrl+Shift+C / Ctrl+Shift+V | Selective history copy / paste in the browser |
| Ctrl+Shift+E / Ctrl+E | Open export options / start current export |
| Shift+B / Shift+M | Panel edge controls / map if built |

## Control map

The [Develop layout](../../src/libs/modulegroups.c) borrows existing widgets. Identifiers
below refer to the processing modules and action paths behind the labels. They are
also the keys to retain for history compatibility. Processing order, color science
and individual slider response follow darktable.

| Photographic task | Fast controls and full tools |
| --- | --- |
| Exposure | `exposure/exposure` |
| White balance | `temperature/temperature`, `temperature/tint`. Color calibration uses `channelmixerrgb` |
| Contrast, brightness and saturation | `colorbalancergb` contrast, global brilliance, global saturation and global vibrance |
| Highlight and shadow recovery | `toneequal` graph and mask exposure compensation. Sensor reconstruction uses `highlights` |
| Levels and curve | `rgblevels`, `rgbcurve` in Adjust |
| Tonal rendering | `sigmoid`, `filmicrgb`, `agx` in Adjust |
| Color editor and grading | `colorequal`, `colorbalancergb`, `colorharmonizer`, `primaries`, `lut3d` |
| Input and monochrome | `colorin`, `monochrome` |
| Crop, rotate and perspective | `crop`, `ashift/rotation`, `ashift`, `flip` |
| Lens and vignetting | `lens`, `cacorrectrgb`, `vignette` |
| Clarity and detail | `contrastntexture/fine details`, `sharpen`, `diffuse`, `hazeremoval` |
| Noise and grain | `denoiseprofile/strength`, `rawdenoise`, `hotpixels`, `grain` |
| Heal or clone | `retouch` with its own tools and shapes |
| Additional retouching | `liquify`, `rasterfile`, `graduatednd`, `overlay`, `enlargecanvas`, `watermark` |
| Local adjustments | A separate processing instance and its [mask tree](../masks_data_model.md), reached via [cursor tools](../../src/libs/tools/cursors.c) |

## Versioned behavior and open limits

The [source notes](Source.md) identify the upstream baseline and explain how to
reverse the downstream changes. The first private snapshot introduced the
workspace, selection and delivery controls. Revision `7ec952d` added pending
recipe retries and verified the first Apple Silicon bundle. Revision `184eafae`
added named albums, the cursor row, mask verification and bounded parallel grouping.
Revision `7cd0f8de` added [startup progress](../../src/gui/splash.c), pinned
comparisons, guarded import names and per-recipe export details. Revision
`489a5f67` adapted [filters and sorting](../../src/libs/tools/filter.c) to narrow
windows and fixed the desktop thumbnail command's exit on macOS. An export
test on that build identified an overwrite risk when an output name selected
the input itself. The subsequent disk changes protect original paths and stage
renders separately.

- **Storage.** [Profile paths](../../src/common/file_location.c) use Develop.
  The SQLite library and data databases remain the primary store. New profiles
  start with XMP writing off. An existing XMP can still be read. Raster masks
  can depend on [additional data](../dtdata_sidecar.md). Do not use this preview
  to migrate a catalog. A cached thumbnail alone cannot replace an offline RAW.
- **Import.** The [copy helper](../../src/common/workflow.c) checks the exact
  destination, including same-name collisions and neighboring sidecars.
  Names belonging to offline originals, versioned XMP or mask data and
  extensionless-stem XMP files stay reserved. Matching bytes at a registered
  or unreserved name count as a duplicate. Other filenames are not
  searched by content. The [import job](../../src/control/jobs/control_jobs.c)
  records batch membership in internal tags excluded from normal tag export.
  A failed write may leave a partial file for inspection. A full disk, card
  removal during a write and simultaneous changes to a source remain untested.
- **Selection.** [Cull](../../src/gui/cull.c) compares 8 by 8 thumbnail color
  grids and aspect ratio with up to 64 recent group representatives. No grouping
  data is written into the source files. [Targeting](../../src/common/act_on.c)
  isolates the active frame and preserves the underlying selection. The similarity
  percentage controls a distance threshold. It is not a confidence score.
  A pin stays within one group. Inspection retains up to two preview surfaces
  with a maximum requested side of 3072 physical pixels. The two views share
  the same relative pan position.
- **Comparison and transfer.** [Comparison](../../src/libs/snapshots.c) reserves
  a separate original even with all snapshot slots occupied. If the initial
  history hash cannot be recovered in the first 64 steps, the session start is
  the reference. [Selective copy](../../src/gui/hist_dialog.c) groups operations
  by instance. [Mask transfer](../../src/common/dtdata.c) checks the selected
  references before changing the destination history. Missing or corrupt
  pixels block that paste. Unrelated offline masks do not block a selected
  unmasked adjustment. Earlier valid entries may remain if a later disk write
  fails. Arbitrary single-slider transfers and automatic subject rematching
  across frames are outside this implementation.
- **Masks.** The [mask controls](../../src/develop/blend_gui.c) retain module
  ownership and the existing undo model. Each Studio adjustment layer is one
  `developlayer` instance with its own shared mask and opacity. Existing local
  instances remain separate. The point-prompt model provides object selection. Dedicated semantic
  sky, subject, background and people controls have not been verified.
- **Albums.** [Library](../../src/libs/library.c) reuses version 3 [Collections
  presets](../../src/libs/collect.c). Rules are dynamic and can match images
  added later. Presets are shared through the data database. The existing
  ten-rule and 255-byte-per-string limits apply. An album of arbitrary manually
  selected images is a separate product decision.
- **Delivery.** [Disk writes](../../src/imageio/storage/disk.c) provide the
  [receipt store](../../src/common/delivery.c) with actual output paths.
  Receipts are local to a profile and library path. They include the image
  variant, import time, history hash, recipe settings, paths, outcome and time.
  The green queue includes failed, skipped, unattempted and outdated recipes.
  [Pending export](../../src/libs/export.c) compares the currently checked
  preset settings as well as the edit revision. Moving a catalog, renaming a
  recipe or removing an already delivered file does not migrate those records.
  External services and files removed after delivery are not monitored.
  The [details dialog](../../src/libs/library.c) reads local records without
  opening destination files or reconnecting drives. Times use the local zone.
- **File conflicts.** The [disk backend](../../src/imageio/storage/disk.c)
  reserves names across in-process recipes. It checks for registered images,
  input aliases and neighboring XMP or mask data, and stages renders beside
  their destination before moving them into place. A failed render can leave
  a hidden `.partial` file for inspection. [Original copies](../../src/imageio/format/copy.c)
  create their image and XMP exclusively. These two files are separate writes.
  A failure can leave an incomplete pair. An original outside this library,
  an alternate mount or a concurrent change by another application may escape
  these checks. Keep originals separate from render destinations.
- **Shortcuts.** New commands use the [action registry](../../src/gui/accelerators.c).
  Shift+B, Shift+L and Shift+M free the plain keys for masking. Some inherited
  gestures and modal cancellation keys still have direct handlers. Complete
  remapping of all application interactions remains unverified.

## Public desktop references

Reviewed December 2026. These are functional references for Windows and macOS,
not measurements of any installed product. Support pages change independently
of the product. Where an article does not identify a release, treat it as
general guidance. The implementation uses original Develop artwork and the
upstream GTK, shortcut, history and RAW processing infrastructure.

- The [interface overview](https://support.captureone.com/hc/en-us/articles/360002468797-User-interface-overview),
  [workspace changes from 15.3](https://support.captureone.com/hc/en-us/articles/5473687650717-How-do-I-customize-my-Workspace-and-rearrange-the-new-tool-tab-icons)
  and [cursor tools](https://support.captureone.com/hc/en-us/articles/360002477037-Cursor-Tools)
  informed the left editing panel, top tools, viewer and filmstrip.
- [Importing into a catalog](https://support.captureone.com/hc/en-us/articles/360002492617-Importing-images-into-a-Catalog)
  and [file naming](https://support.captureone.com/hc/en-us/articles/360002529417-Name-files-when-importing-images)
  describe the source and destination workflow. [Culling from Pro 23](https://support.captureone.com/hc/en-us/articles/7185822431645-Culling-images)
  informed grouping, thresholds and advancement. The matching algorithm is independent.
- [Compare Variant](https://support.captureone.com/hc/en-us/articles/360002481017-Compare-Variant-Pro-Studio)
  and [Viewer modes](https://support.captureone.com/hc/en-us/articles/360002473598-The-Viewer-modes)
  informed pinning and comparison. Develop limits the pin to a single group
  and synchronizes magnified previews by default. These choices are provisional.
- [Shortcut sets](https://support.captureone.com/hc/en-us/articles/360002490637-Keyboard-shortcut-sets),
  the [Capture One 20 hotkeys](https://support.captureone.com/hc/en-us/articles/360003399778-What-are-the-hotkeys-in-Capture-One),
  [before and after](https://support.captureone.com/hc/en-us/articles/360008828758-Comparing-images-with-the-Before-After-feature)
  and [copy and apply](https://support.captureone.com/hc/en-us/articles/360002401957-Copy-and-Apply-adjustments-and-layers)
  describe commands whose current factory bindings may vary by version and keyboard.
- [Layers and masks](https://support.captureone.com/hc/en-us/articles/360002601658-Overview-of-Layers-and-Masks),
  [linear gradients](https://support.captureone.com/hc/en-us/articles/360002626538-Editing-the-Linear-Gradient-Mask),
  [mask visibility](https://support.captureone.com/hc/en-us/articles/360002623258-Displaying-masked-areas)
  and [AI masking from 16.3](https://support.captureone.com/hc/en-us/articles/14055231933853-AI-Masking)
  describe the reference interactions and the broader semantic tools.
- [Smart album rules](https://support.captureone.com/hc/en-us/articles/360002526218-Create-a-Smart-Album)
  and [export recipes](https://support.captureone.com/hc/en-us/articles/360021057158-Export-Recipes)
  informed the organization of Library and Export. The receipt semantics above
  are Develop decisions.
