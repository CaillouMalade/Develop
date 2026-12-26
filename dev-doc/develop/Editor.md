# Develop Studio 1.2 editing guide

December 2026. This revision follows Studio 1.1 at local `4f876563` and
private source `9bfa6edf`. The [workspace](Studio.md) and [source history](Source.md)
describe the starting point. Use disposable copies and an isolated profile
when testing. See [compatibility](#compatibility) before opening old edits.

## Workspace changes after 873838be

The starting source was local `cd9e204c` with the saved-control and
single Scale fixes (tree `395097de8563`). The editor still uses darktable's
processing modules, history and original operation IDs. This pass changes
the [Studio layout](../../src/gui/studio_tools.c), input and fitted viewer.

The default tool column is 305 logical pixels wide. In **Adjust**, the
RGB histogram, camera settings and Layers & Masks stay above the scrolling
tools. In **Details**, Navigator and the 100% Focus view start pinned.
Pinning and moving sections still work. On first use after an older layout,
Studio keeps disclosure and pin choices, restores the two pinned Adjust
sections and rebuilds the order of the tabs whose contents moved. Library
and Shape keep their old order. The [browser](../../src/gui/studio_browser.c)
sits below the viewer and metadata by default. Automatic placement
reduces the filmstrip height on short windows. Choose Right to keep a
side browser or Bottom to keep a full-height strip on a short window.

The browser toolbar switches between grid, right browser and bottom
filmstrip. Date uses capture time. The order and direction apply to the
collection. The count reflects visible selections as you search or filter.
Use the ellipsis at the right of Search to filter by a minimum star rating
or a green color tag. In the right-hand browser and narrow windows, use
the filter button next to Search. Clearing the text keeps the rating or
color filter. Choose All ratings and colors to clear it.
In the filmstrip, hover over the number and star beneath a thumbnail
to show all five ratings. Click a star to set the rating. Click that
star again to clear it. The controls below the viewer rate the current
image. The color tag to the left of the stars opens the color menu.
Click the camera tab for image information or History to review edits.
Right-click the current thumbnail for Show image information.
Click either again to return to your previous tools. All Tools opens
the full tool list. The section menu contains Pin section or Unpin
section, related tools and additional controls. The header offers copy
and apply, reset and presets where available; Layers & Masks adds a
plus for a new layer. Copy and apply writes the tool's settings into
the other selected images as one undo step. A tool that shares its
module with another, as Sharpening and Noise Reduction do, copies only
the fields of its own rows. Right-click the button or press the Menu
key for its menu, which also opens the full tool.

With the photo focused, press **F6** to reach the viewer's layer selector.
Tab once for the plus, twice for the menu. Space activates a button.
In a menu, use the arrows to move the focus outline. Escape closes the
menu. Press F6 again to return to the photo. The shortcut is listed as
**Focus viewer controls**. With focus back on the photo, Tab still toggles
the panels and Space still advances.

The [automatic controls](../../src/gui/studio_tools.c) on the Image
Layer measure the latest completed preview of the whole composition,
including existing adjustments. Zooming in does not restrict the sample.
Wait for the preview if an edit is still rendering. Apply the correction
once, inspect the result and use Undo to roll back the whole section.

- The Exposure wand estimates a correction from median luminance and
  highlight headroom. It changes exposure by at most two stops per use.
- The High Dynamic Range wand adjusts Highlight, Shadow, White and Black
  together. It uses the 90th, 20th, 99.5th and 1st luminance percentiles,
  with a limit of 40 display units per control.
- The White Balance wand estimates temperature and tint from low-chroma
  midtones. It respects the camera calibration lock. It leaves the image
  alone when it cannot find usable samples. Intentional casts and scenes
  without a neutral reference can mislead the estimate.
- Levels uses the active channel. The toolbar's
  [Auto Adjust](../../src/gui/studio.c) uses the same Levels action.

Share online explains how to prepare a local export. It has no service
connection or upload action.

| Tool | Operation and limits |
| --- | --- |
| Style brushes | Dodge, Burn, Clarity and Color create a selected empty layer with +0.50 EV, -0.50 EV, +30 clarity or +20 saturation. Paint the adjustment onto the image. |
| Match look | Sample a reference, then choose another image and click Match image. [Color mapping](../../src/iop/colormapping.c) matches clusters and the tone histogram. The reference is held in this session. The applied result saves its own parameters. |
| Exposure | Native exposure, RGB contrast, global brilliance and global saturation. Starting values still follow the input and existing edits. |
| White balance | Native temperature and a tint of `100 × (1 − green factor)` with neutral at zero. The underlying module's locks still apply. |
| Color Balance | Master uses RGB offset. In 3-Way, Midtone (power) sits above Shadow (lift, left) and Highlight (gain, right). Drag inside a rim for hue and chroma, the left arc for saturation or the right arc for lightness. Double-click the wheel to reset the zone or an arc to reset only that value. Undo restores the state before the first click. Inside the rim each wheel is filled `#222222`, darker than the panel. |
| Black & White, Clarity | Monochrome filtering and [contrast and texture](../../src/iop/contrastntexture.c). Fine, Natural and Broad use base detail levels 8, 5 and 2, limited by image dimensions. Natural also restores halo control and noise bias. Clarity changes medium detail and Structure changes fine detail. |
| Dehaze | [Haze removal](../../src/iop/hazeremoval.c) estimates atmospheric color in Auto. Use the Shadow Tone menu, swatch or eyedropper to set a color. Distance controls depth separately. |
| Vignetting | Amount drives the native vignette brightness. Method picks Elliptic (automatic ratio) or Circular (ratio 1) and shows Custom for any other ratio. Start, falloff and shape (fall-off start, fall-off radius and shape) follow in the tool; saturation sits in the section menu. |
| Focus | Drag the crop to pan. Use Center to Eye to aim manually by clicking in Navigator. Center returns to the middle of the image. The loupe button resets magnification to 100%. The Focus menu controls viewer fit, actual pixels and focus peaking. A separate second viewer takes priority. There is no face or eye tracking. |
| Noise Reduction | Apply Enhanced Denoise toggles [profiled denoise](../../src/iop/denoiseprofile.c). The Impact rail spans 0.05 to 100, or 0.001 to 2 in the processing module. For example, 50 means strength 1. Impact is inactive when profiled denoise is off. This is separate from the four manual controls. It uses the module's available profiles and fallback settings. |
| Film Grain | Impact adjusts strength. Granularity uses a logarithmic scale on each side of 50. Values of 0, 50 and 100 correspond to ISO 20, 400 and 6400 in the grain model. Small steps respect its integer precision. Uniform, Balanced and Midtones set midtone bias to 0, 50 and 100. Fine Grain and Coarse Grain use midtone bias 100 and the grain module's ISO 400 and 3200 sizes. |
| Dust Removal, Purple Fringing | Remove Dust starts a circular repair. Click the spot and drag the source to refine it. The adjacent menu starts a circle, ellipse or path repair. Defringe offers Global, Local and Fixed thresholds. Dust targeting is manual. |

Click a wheel name, right-click a wheel or press Enter with the wheel
focused to edit numbers. Page Up and Page Down switch zones. The left and
right arrows adjust hue and the up and down arrows adjust chroma.
Use comma and period for saturation and the brackets for lightness.
The saturation handle starts at the bottom of its arc. Drag up to
increase saturation or Shift-drag from zero to reduce it. A negative
setting colors the arc cyan and keeps its sign on the next drag.
Hold Shift when starting the drag to reverse the sign.

### Develop controls

The [control library](../../src/gui/studio_controls.c) draws the rail,
handles, precise value popovers and graph markers. Drawer sliders still
use the [module's model](../../src/bauhaus/bauhaus.c), including its
range, unit, step, response curve and picker. A narrow row or a picker
can shorten a rail. Use the Dehaze or Film Grain section menu to
adjust Distance or Tone Bias. They remain independently editable.
If a label is too long, hover over the label to read its full name. The
accessible name of the value field also includes the whole name.

For [mask boundaries, Retouch preview and Relight](../../src/dtgtk/gradientslider.c),
select a handle with Tab, nudge it with the arrows or press Enter for a
numeric field. Retouch also exposes the number of wavelet scales, current
scale and merge boundary as synchronized controls alongside the diagram.
Viewer zoom, browser and import thumbnail sizing, Cull similarity and
export quality use the same range component. Changing view or export
options does not append to image history.

[Surface binding](../../src/gui/studio_surfaces.c) applies to both Studio
and the optional panel layout. GTK still hosts windowing, layout, focus,
text editing, semantic buttons, lists, menus and accessibility. Develop
supplies the control presentation, [icons](../../src/gui/studio_icons.c),
[palette](../../data/themes/chunk-studio.css), option picker,
[color](../../src/gui/studio_swatch.c) and [type](../../src/iop/watermark.c) pickers and
[file controls](../../src/gui/studio_location.c). The module-specific
graphs visualize their own data. Changing presentation does not migrate
edit parameters.

The [file and folder dialog](../../src/gui/studio_files.c) browses local
and mounted locations with GIO. Use Ctrl+L for a path, Ctrl+F for search,
Alt+Left and Alt+Right for folder history, Alt+Up for the parent folder,
Ctrl+H for hidden files, Ctrl+Shift+N to create a folder and Ctrl+Enter
to confirm. The primary application modifier also works for Ctrl actions.
Escape first dismisses a pending replacement, new folder entry or search.
Open dialogs can accept multiple files if the tool allows it. The Save
dialog asks before replacing an existing file. The calling tool still
owns the write and its destination checks.

## Adjusting values

Scroll vertically with the pointer over the **track**. Up raises the
displayed value. Labels, gaps and Alt over a track scroll the tool stack.
Turn off the Studio scroll preference under Miscellaneous > Interface to reverse
the Alt behavior. No click or focus change is needed. A short sequence of
wheel events makes one undo step. A smooth scroll already moving the panel
continues scrolling when it passes over a track.

| Input | Effect in the [Studio controls](../../src/gui/studio_tools.c) |
| --- | --- |
| Wheel, Up or Down in a field | One displayed step. Exposure moves by 0.10 EV, HDR by 1. |
| Shift + step or Page Up/Down | Ten steps |
| Ctrl or Command + step | One tenth of a step, down to the displayed precision |
| Drag with Shift, Ctrl or Command | One tenth of normal travel from that point onward |
| Double-click track | Restore the processing control's default, which can vary by image |
| Enter or Escape in a field | Commit or discard the text |

The exposure track spans -4 to +4 EV. Older values outside the track can
step back in. Image [HDR](../../src/iop/develophdr.c) and masked layers
share the [same tone weights](../../src/iop/develop_tone.h). Black,
Shadow, Highlight and White peak at -5, -2, +1 and +4 stops relative to
18% gray. Weights interpolate linearly between neighboring peaks and
hold the outside bands at either extreme. Each slider spans -100 to +100.
A value of +50 contributes +0.75 EV at that band's peak. Zero is neutral.
Setting all four equally changes overall exposure. The old Tone Equalizer
stays available in All Tools with its original parameters and rendering.

[GTK input](../../src/gui/gtk.c) normalizes wheel and smooth events.
Studio accumulates fractional vertical units, discards direction residue
on reversal, ignores predominantly horizontal motion and keeps the
current keyboard focus. Stops, target changes and a pause over 350 ms
end a burst. The [history recorder](../../src/libs/history.c) uses a
[gesture boundary](../../src/develop/develop.c) during synchronous
updates. This keeps a drag or quick wheel sequence together and separate
from the next gesture. Trackpad acceleration and hardware direction on
macOS still need physical evaluation.

## Color ranges

Expand **Adjust > Color editor**, choose the dropper and click a colored
area of the image. Escape cancels an armed pick. The dot marks the sample.
Drag either side of the wedge to change hue limits and its inner or outer
handle to limit saturation. Drag inside to rotate it. The dotted outline
shows the transition outside the solid boundaries. The selection preview
dims unselected colors in the viewer only. Use + for another range and
the range menu to switch. The separate **Color equalizer** opens the
original multiband editor.

The [color range operation](../../src/iop/developcolor.c) uses the
working RGB profile and Yrg chromaticity. Hue is angular, saturation
measures distance to the working RGB boundary at fixed luminance, and
Lightness ranges from -1 to +1 stop. Smoothness expands the feather from
1 to 41 degrees in hue and from 1 to 21 percentage points in saturation.
The sample and all eight possible ranges use the input to this operation.
Ranges may cross zero degrees. Overlaps accumulate adjustments without
moving the original membership test. Deep shadows and near-neutrals are
protected. Wheel swatches are illustrative sRGB colors. The displayed
angle is not an sRGB HSL angle.

## Layers and masks

Click **+** above the viewer from any editing tab. The new empty layer is
selected in **Adjust > Layers and masks** at 100% opacity. Paint on the
image or click **Fill** to apply the settings. Right-click + to start
filled. Select **Image layer** to return to the original controls or
click another layer's name to edit it. The eye toggles visibility.
**Refine** opens the module mask controls. Drawings, gradients and
available object masks use the existing [mask tree](../masks_data_model.md).

[Studio](../../src/gui/studio_layers.c) creates one
[processing instance](../../src/iop/developlayer.c) per layer. Exposure,
contrast, brightness, saturation, four tone bands, warmth, tint, vibrance,
clarity and structure run together. Its mask and opacity blend the combined
result once. An unpainted empty layer has no effect. With shapes present,
the native mask controls coverage. The thumbnail represents drawn coverage.
The layer's tone bands overlap in stops relative to 18% gray. Setting all
four to +100 adds 1.5 stops. Warmth and tint are relative RGB gains.

This is a defined set of adjustments. Image-level geometry, demosaicing,
white balance, color ranges, curves and noise controls retain their own
operations. An image-level editor does not silently become part of a
layer. Existing single-tool masked adjustments still use their original
instances. Object masks require the backend and a compatible model.

**Select**, after the object tool, adds a mask of the subject, the background or
the sky. The menu of **+** makes a new layer with one. The
[line below the tools](../../src/gui/studio_masks.c) shows its state and what can
be done about it. The mask is found in the original photo, so other adjustments
do not change it. Copying the layer finds it anew in each photo. After a copy to
several, the text beside linked editing counts the masks and lists the photos
that need a look. An interrupted batch is offered again at the next launch.
A model has to be [installed by hand](../AI_Tasks.md#models). A build without AI
shows and exports the masks that were found, and refuses to export the others.

## Tone, optics and detail

- [Levels](../../src/iop/developlevels.c) has RGB, Red, Green and Blue tabs.
  Drag the input endpoints and midtone or either output endpoint. The
  five values can also be typed. Black, gray and white samplers share
  the native picker. Auto uses the current input histogram with 0.1%
  clipped from either tail. An initial activation may need a preview.
- [Curve](../../src/iop/developcurve.c) adds a separate Luma channel.
  Click or sample and add a point. Drag to adjust, then use the readout
  or arrow keys to refine it. The [perceptual axis](../../src/iop/develop_tone.h)
  is CIE lightness scaled to 0-255. Individual channels run before the
  RGB master. Luma scales linear RGB together, with gain limited to 8.
  A preview histogram shown before a tool runs is distinguished from
  its input histogram. Interpolation remains available in the full tool.
- In **Shape**, use [rotation and keystone](../../src/gui/studio_optics.c)
  for quarter turns, flips, rotation and lens shifts. Choose automatic
  detection, a rectangle or lines, adjust the guides, then fit one or
  both axes. [Amount](../../src/iop/ashift.c) applies 10-120% of the
  perspective shifts and shear. It leaves rotation alone. Done commits
  the native framing. **Lens correction** follows the [profile and
  metadata support](../../src/iop/lens.cc) of the input. Embedded
  distortion and falloff are multipliers. Manual vignette strength
  is separate. A full profile chooser is still available.
- **Details > Noise Reduction** starts with [AI denoise](../../src/iop/developenhance.c).
  A model removes the noise from the raw data once, in the background, and the
  result is stored with the library. The photo stays as it is until then. Amount
  mixes the result with the raw data and does not run the model again. The
  original file is not changed and no second file is made. Copied to other
  photos, it runs in each, with a count beside linked editing. It needs a 16-bit
  Bayer raw file and a [raw denoise model](../AI_Tasks.md#raw-denoise-in-the-edit). Other
  files get a link to the tool that writes a new DNG. An export waits for the
  result, and fails when it cannot be had. The size of all results, their limit
  and **delete unused** are in **preferences > storage**.
- **Details** exposes [manual detail processing](../../src/iop/developdetail.c).
  Single Pixel limits isolated outliers. Luminance and Color threshold
  independent components of a wavelet decomposition. Details restores
  luminance texture. Sharpening works on log luminance with radius in
  pixels and Amount in percent. Threshold uses hundredths of a stop in
  Details, so 1 means 0.01 EV in the full tool. Radius and Threshold
  use logarithmic rails to make low values easier to adjust. The fields,
  wheel and keys retain the original units and increments. Halo Suppression
  limits overshoot relative to local extremes. Judge detail at 100%.
  At zero grain Impact, Granularity is dimmed. You can still set a size
  before increasing Impact.
  Profiled denoise, unsharp mask, defringe, hot pixels and film grain
  remain separate operations.

These are independent implementations. There is no measured rendering
match to another editor, camera-specific noise calibration for the manual
controls or claim about identical lens profiles. The crop remains bounded
by the processed image. AI reference cropping, a dedicated perspective
loupe, and diffraction and moire controls are outside this
pass. The existing crop guides and advanced tools remain available.

## Compatibility

The [order tables](../../src/common/iop_order.c) add seven disabled-by-default
operations without reordering previous ones. `developenhance` follows
`rawprepare` and only holds settings: the raw data is exchanged before the first
operation. An older build ignores it and shows the photo with its noise. `developdetail`
precedes color calibration. `developcolor` follows the color equalizer.
`develophdr` and `developlayer` precede the RGB saturation curve. `developlevels` and
`developcurve` follow tone mapping. Their version 1 parameters, layer
instances and masks travel in native history and export. The
[HDR kernel](../../data/kernels/basic.cl) and CPU implementation use the
same working-profile luminance and weights.
The other new operations run on CPU. OpenCL can run surrounding stages.
Mixed pipelines incur transfers. Haze removal version 4 restores previous
parameters with automatic shadow tone.

`ashift` version 6 loads previous perspective settings at 100% Amount.
Existing equalizer, curve, levels and single-operation local edits remain
accessible in the original modules. The new image controls do not import
their values. Switching to the full workspace changes the UI while keeping
the new processing operations. Changing back to an older binary can lose
new settings. Use a backup made before the upgrade to roll back. Keep
originals, catalog, XMP and any dependent mask data together.

## What was verified

The [Windows desktop command](Source.md#desktop-validation) runs the
[gesture driver](../../src/tests/develop_studio.c) and
[processing tests](../../src/tests/develop_processing.c). The
[smoke driver](../../src/tests/develop_smoke.py) generates all inputs.
It uses a fresh profile, a second launch and a copy seeded with older
panel and shortcut settings. It compares decoded RGB values rather than
comparing compressed files or thumbnails.

| Check on Windows x64 | Observed result |
| --- | --- |
| GDK wheel, smooth deltas and keyboard | Six wheel steps moved Exposure from 0 to +0.60 EV. One undo restored zero. Fractional steps accumulated without moving focus or the panel. One Up key moved Highlight from 0 to 1. |
| Layers | A new layer was active immediately, including from Retouch. Empty and undone brush edits exported identically to the original. The masked result survived redo, navigation and a second launch. |
| Color | Point and area samples produced editable ranges. Selection preview did not change the export. The hue sweep covered 37 angles on two 32 x 32 x 32 RGB grids, one containing negative and extended values. Peak absolute luminance error was below 0.000005 with Lightness at zero. |
| Tone | Master and channel levels, a separate Luma curve and an individual channel curve each changed the export. The Luma test preserved the channel ratios. Highlight, Shadow, White and Black together gave increasing output at -50, 0 and +50. |
| Geometry and optics | Flip undo restored the original orientation. A version 5 perspective edit rendered identically to Studio 1.1 at 1367 x 946 pixels. Independent distortion and falloff changes on a generated [DNG with OpcodeList3](https://helpx.adobe.com/content/dam/help/en/photoshop/pdf/DNG_Spec_1_7_1_0.pdf) produced distinct results. Zero correction restored the baseline. |
| Detail | On a 0.05 to 0.50 linear step, Amount 100 and Threshold 0 raised the bright edge to 0.99448. Halo suppression 100 kept the edge at 0.50. Luma noise RMS fell from 0.01038 to 0.00020 with Luminance 50 and Details 0, then rose to 0.00968 at Details 100. The tiled and full detail buffers matched. |
| GPU interoperability | CPU and mixed OpenCL output differed by at most one level per RGB8 channel for a synthetic DNG, a masked layer and a combined edit. This earlier comparison exercised the five CPU operations. |

### Reference layout and control checks

The starting point for this pass is the local source tree
`ef8944b556cff61e15e766a2200c63bd7bcc1a62`. It appears as **Revised**
in the earlier audit below. Use separate profiles for comparisons and
rollback. No processing parameter format, database version or external
dependency changed.

The [window tests](../../src/tests/develop_studio.c) use generated media
and a disposable profile. They measure the editor content area. They omit
operating system window borders and menus. The three captures show one
3600 x 2400 synthetic DNG. The two Adjust views have identical image pixels.
The Details view applies luminance and color noise reduction, with Fine
Grain selected at zero Impact. All three show the same two-star rating.
Engine defaults for other images are unchanged.

| Measured in the 1585 x 1131 layout | Result in logical pixels |
| --- | --- |
| Tool column, toolbar and viewer strip | Width 304, as in the reference, whose divider sits at x = 303. Toolbar ends at 85, viewer strip at 113. Toolbar captions center around y = 73. The cursor strip starts at x = 565 and measures 481 across. |
| Layer selector | Image Layer centers at x = 438.5 beside the arrow in a field spanning x = 391–497. The adjacent plus creates an empty layer. The arrow opens empty and filled choices. |
| Pinned tools and browser | Tabs end at 119, histogram at 240, Layers & Masks at 266. The browser starts at 996 with 98 x 68 thumbnail slots, Date at x = 394–534 and Search at x = 1135–1575. |
| Search and camera settings | The filter ellipsis centers at x = 1562 and the selection count at x = 945.5. The ISO, shutter and aperture line moved up five pixels inside the same histogram allocation. |
| Fitted image and metadata | At 1x the image covers x = 416–1473 and y = 193–898, the same pixels as the reference. Metadata centers at y = 910 and 910.5 at 1x and 2x. Visible marks in the two-star strip occupy x = 1352–1463. |
| Adjust, first row at top, Exposure closed | Midtone center (144, 702), Shadow (71, 808), Highlight (216, 808). The rims have radius 39 and the arcs have radius 56 with a 35° sweep on each side of horizontal. The rim has red at right, green at top and blue at lower left. |
| Adjust, Exposure at 0 and HDR open | Row centers at 365, 389, 413, 437 and 497, 521, 545, 569. Rail x = 99–225, thumb 14 x 10, field x = 240 with size 40 x 18. |
| Details, scrolled | Navigator content 228 x 152 at (38, 153), Focus 303 x 250 at (0, 341) beside the separator. Radius centers at 680, Halo Suppression at 728 and Purple Fringing starts at 1110. |
| Focus controls | Minus, plus and loupe center at x = 74, 238 and 285. The rail spans x = 88–227. Focus Area spans x = 102–294 at y = 638. |
| Viewer and Focus zoom | The two thumbs measure 20 x 8. The Fit label centers at x = 1409. The fitted thumb centers at x = 1458 at 1x and 1457.5 at 2x. Focus at 100% centers at x = 138 at both densities. |
| Inline menus | Clarity Method and Film Grain Type span x = 102–278. Dehaze Auto ends at 222. The 17-pixel swatch spans x = 240–257, with the picker centered at 273. |

In repeated window captures with the same edits, only the photo varied.
In the 1059 x 706 photo, ten Adjust pixels and 15 Details pixels differed
by one 8-bit level. At 2118 x 1412 the counts were 28 and 43. Both
higher-resolution variants were present before the scheduling change.
The cause of the difference in the on-screen images is unknown.

For an independent output check, three Adjust saves had the same first
14 history items as four Details saves. The latter added detail and
grain. CPU exports from these seven saves produced identical RGB8 pixels
within each edit at 1059 x 706, 2118 x 1412 and 3600 x 2400, for 21
renders in total. The hashes of all seven originals, import copies and
saved edits were unchanged.

The [zoom rails](../../src/gui/studio_controls.c) use the same geometry
for painting and pointer movement. Focus maps the square root of the
percentage onto the rail. That gives more space to the low end of its
25–400% range. The viewer uses the actual fitted scale for the current
photo at one tenth of the travel, with linear stops on either side.
Both ends remain accessible. The viewer uses the full linear range
when Fit falls outside its limits. Keys, numeric entry, wheel steps
and accessible values retain their original units. Beginning a second drag
on a rounded stop and returning to within one logical pixel of the Fit
mark restores Fit. The [canvas resize](../../src/control/control.c) then
updates the reported zoom after the viewer margins have settled.

The device scale and the interface size are independent. With a 2x
backing surface, the [main viewport](../../src/develop/develop.c)
previously retained its initial 1x scale. The 100% button could report
one source pixel per device pixel while the full frame was rendered at
half that resolution. A 1059 x 706 Fit area now requests a 1059 x 706
frame at 1x or 2118 x 1412 at 2x. The full frame at 100% uses scale 1
at both densities. The [Focus crop](../../src/gui/studio_context.c)
aligns to the integer center of the source region even when the extra
pan margin changes its width from even to odd.

The [horizontal browser](../../src/gui/studio_browser.c) draws the
selection frame in the 98 x 68 slot at (309, 1024). The three-pixel gray
border sits inside the slot. The image keeps its aspect ratio. The rating,
tag, filename and pointer targets share the same horizontal offset. The
13-pixel color tag stays in place when the count expands to five stars.
A six-pixel separator marks the end of the pinned area without moving
the first scrollable control. The fitted metadata has no lower rule.
The tests click each of the five stars in the strip and separately in
the viewer. The idle Impact and Granularity labels reach `#c3c3c3`.
Only the tracks, thumbs and values dim. Granularity remains editable
when grain has zero strength and its idle thumb is `#414141`.
The denoise checkbox starts at x = 25 and its label starts at 45.
Remove Dust ends at x = 239, as in the reference. Its adjacent circle and arrow open the
same manual Circle, Ellipse and Path tools. The empty denoise checkbox has a
`#191919` fill and `#8a8a8a` edge, giving about 4:1 contrast against
the panel and 5:1 against the fill.

The wheel labels center at x = 44, 144 and 240, with a measured ink offset of
at most one pixel. The outer labels start six pixels above the Midtone label.
Clicking a label opens the zone's numeric controls. The test checks arc
gestures from neutral to +50 and to -50. A displaced double-click resets a
control without leaving the first press as a separate undo. Resetting a wheel
also restores its saturation without changing the other two zones. Undo and
redo checks compare the saved output, including every image channel.

The fixture uses Radius 0.8, Threshold 1, Halo Suppression 0, Luminance 50,
Details 50, Color 50 and Single Pixel 0. Profiled denoise is off and its
Impact shows 50. Fine Grain shows Granularity 50. A label wider than its
76 x 24 area, such as Halo Suppression, is cut on one line as "Halo
Suppr...", in a row as tall as its neighbors, as in the reference. The
area ends where the track starts. Luminance, Single Pixel and Granularity
stay whole. The label's tooltip, track and entry keep the full accessible
name. The test enters these values under a decimal comma, switched for its
own process only, and checks that Radius shows "0,8".

The scrolled Details state is reached with smooth wheel events over the
tool stack, not by setting the adjustment. Navigator and Focus stay above
it. Radius is the first row below them, centered at y = 680, Dust Removal
shows Remove Dust, and the Purple Fringing header starts at y = 1110. The
wheel then reaches the end of the stack, past Purple Fringing, and returns
to the same position. At minimum the handle centers at x = 109. Radius 0.8
centers at 136 and Threshold 1 at 137. The panel ends at x = 288. From
there to the `#191919` divider at x = 303 the gutter, in the column's own
color, holds an eight-pixel `#515151` thumb at x = 291–298, as the
reference does.
The 14-pixel regular-weight headers start at x = 31, with their first ink
at x = 32. The chevron centers at x = 20. Exposure, HDR and White Balance
use 17-pixel button slots.
Their symbols measure 10–12 pixels across and center within half a pixel of
x = 197, 214, 231, 248 and 265. Pinned menus center at 283–283.5.
Threshold 1 is stored as 0.01 EV. Changing it with Amount at zero left
the exported pixels unchanged.

Reading the resolved Pango font on labels found that requesting 500 from
the regular Segoe UI family selected weight 400. On this system the revised
font list selected Yu Gothic Medium at weight 500 for the toolbar captions,
section titles, slider labels and inline choices. Short numeric values
use Segoe UI Semibold at 12 and 24 physical pixels. The focus outline
sits inside the field to keep the same height. Headers render at 14 and
28 physical pixels. Histogram metadata and inactive wheel tabs retained
regular weight. Other platforms can resolve a different installed face.

In a 1x capture, the contrast-weighted area of the zero in Exposure
increased from 25.6 to 30.5 equivalent foreground pixels. The count
increased from 339.2 to 373.4. These comparisons integrate the gray
values above the local background relative to the text color. They
measure the change in weight on Windows only.

The last toolbar caption ends 13 to 14 logical pixels from the right.
Its button ends seven pixels from that edge, previously 109 pixels at
1x and 111 at 2x. The cursor strip gains 50 pixels at a width of 1500.
The compact layout appears below 1400. At 1x and 2x, resizing to 1399,
1400, 1499, 1500, 1585, 1280 and 1130 logical pixels in sequence gave
the requested width and left each displayed caption intact. The wheel
tabs have a one-pixel baseline. Each right-hand arc ends at `#4a4a4a`.

The 40 x 18 value field reduces its horizontal inset at five characters.
Six or more characters also use smaller type. The tests compare the
actual text limits with the editable area for a white balance of 12000
and a grading angle of 117.50. The former previously clipped the first
digit at 1x, even though the text fit the outer bounds of the field.

At 2x the Exposure header starts at y = 645 and ends at 697. The HDR header
starts at 906 and ends at 958. The label edges vary by up to one logical pixel
with font rasterization. The checks sample the lossless captures, before JPEG
encoding. They cover supplied positions and colors on Windows. They cannot
establish an exact match on a different display or platform.

#### Control coverage

The [file and folder dialog](../../src/gui/studio_files.c) replaces 27 native
dialog construction sites and two remaining chooser buttons. Five entry
completion paths now use the [suggestion list](../../src/gui/studio_controls.c).
The inventory counts the desktop
source, including optional Lua, and excludes separate command-line, chart and
test programs. The inventory also found 14 combo box, 38 spin field and seven
notebook construction sites. Develop supplies their presentation and uses GTK
for their models and keyboard infrastructure. The running audit checks mapped
instances.

| Desktop source inventory | Visual52 | Previous pass | Current |
| --- | ---: | ---: | ---: |
| Files scanned | 833 | 837 | 839 |
| Stock scale construction sites | 5 | 0 | 0 |
| Stock toggle and combo cell constructors | 22 | 0 | 0 |
| File chooser button constructors | 3 | 2 | 0 |
| Native file dialog constructors | 24 | 27 | 0 |

Use Ctrl+Space for suggestions in a supported entry, Up and Down to move,
Enter or Tab to accept and Escape to close. The interaction tests include
a stationary pointer, text with multibyte characters and a cursor in
the middle of a filename expression. The file chooser checks include
search, filtering, navigation, multiselection, cancellation, typed paths
and the replacement confirmation without replacing the original file.

The same paired chevrons mark a choice in Adjust, the image layer
selector, Export and the advanced tools. Disclosures keep a single arrow.
The selector reserves the inset and chevrons when it requests space.
In the [docked layout](../../src/libs/tools/filter.c), reopening Filters
and Sort could reuse the size of the empty menu after its controls
moved back to the toolbar. A fresh popover now takes the same live
controls on each opening. At a logical window width of 1152, the test
checks that the menu can contain both rows on both openings, then
expands to 1920 and checks that the controls returned to the toolbar.
Two Windows runs passed 367 workflow checks each. Decoded filter menu
captures matched on both openings within each run. The gesture fixtures
use a fixed 96 DPI to keep source coordinates comparable. The separate
drawer audit explicitly exercises both 96 and 192 DPI.

The [resource list](../../data/develop-ui.gresource.xml) includes the
stylesheet, logo and ten icons. Both Windows libraries contained all
12 files, verified against the source bytes.

The [instrumented audit](../../src/gui/studio_surfaces.c) checks styles,
mapped control types, rendering hooks, accessible ranges and tree cells.
A stock check box, switch or tree view counts as styled-only: the skin
colors it, but GTK still draws its marks and rows. Each one is reported
once as a `styled-only` fallback, and the run fails at its end after every
other check has run. [Studio checks and lists](../../src/gui/studio_list.c)
replace them: a check keeps GTK's toggle model, keyboard activation and
check box role and paints its own mark. A list paints only its visible
rows and creates an accessible list item for a row when a reader asks,
with the selection exposed through the list.
The audit also reports entries with a stock completion popup or theme icons.
Search originally passed the image check because its icons live inside
the entry. The [surface binding](../../src/gui/studio_surfaces.c) now
supplies the two Develop SVGs directly, including when typing brings
back the clear icon. This keeps the clear action, keyboard focus and
display scaling. In the wide browser the clear target ends four logical
pixels before the ellipsis. In the combined search test, filtering five
generated files for green reduced the list to one image. An incompatible
filename left no edit target. Clearing the filename kept the green filter,
and clearing the filter restored all five images. Both mouse and keyboard
activation worked in the bottom strip and the right browser at 96 DPI,
192 DPI and a 2x backing scale.

At each density the clean run opened 106 All Tools entries across 192
drawer states. The docked pass expanded 96 processing tools with
separate traversal of their pages and expander states. It checked
166 page regions at 1x, 161 at 2x and 22 other panels at both scales.
At each scale the audit recorded 27,743 control checks, including 17
shortcut hints. It found no fallback on these routes. A single control
can appear in more than one state.
The [keyboard test](../../src/tests/develop_studio.c) starts on the photo,
moves through the layer selector and plus, then opens the adjacent menu
and creates a filled layer. Before the [dispatcher change](../../src/gui/accelerators.c),
Tab could hide the panels and Space could advance to a different image
while a button had keyboard focus. With this change, those keys follow
the focused control through the window's normal keyboard handling.
Separate runs at both densities verified the saved empty and filled layer
parameters, the denoise switch in both states and the visible focus outline
on the selected layer and repair options.

The viewer used to set Fit margins inside the size allocation callback.
After two presses of Tab the panels returned, but the photo retained
the larger projection until the next image change. The
[viewer](../../src/gui/studio.c) now schedules the margin update
after allocation when its size changes. At 1585 x 1131 the regression
test checks the frame at (407, 183) with size 1078 x 726, then at
(0, 113) with size 1585 x 990 with both panels hidden, and finally
at its original bounds. On both 1x and 2x backing surfaces, restoring
the panels reproduced the starting screenshot pixel for pixel.
Space advanced to the next image, and Backspace returned to the
first image with the same pixels.

A negative test inserted a stock scale, calendar, completion popup,
entry icon, checkbox cell, unregistered focusable widget and a hint in
the old text color. The audit reported all seven at both densities.
These results cover only the routes exercised.
GTK is still the host for text, focus, accessible objects and input.
The test desktop had no physical monitor profile and used sRGB.

The [shortcut hints](../../src/gui/accelerators.c) use the workspace
font list and palette. A missing work area on the test desktop let GTK
shrink the text to the width of one word. At 192 DPI, the slider hint
was 144 x 892 pixels. Its window passed the style check while the
label still rendered in the old colors. The hint now requests the
unwrapped text width up to 320 logical pixels as a minimum. The audit
checks its resolved foreground separately.

Captures of six slider hovers per density measured 263 x 84 at 96 DPI
and 531 x 152 at 192 DPI. The foreground was `#c3c3c3` over `#2d2d2d`.
Shift+T turned hints off and on in both runs. Ten Pixman rectangle
warnings at 192 DPI fell to zero. GDK still reported 23 missing monitor
warnings per audit, covering the work area, geometry and pixel structure.
Placement near a physical screen edge remains unverified.

During concurrent launches one run took 317 s to reach display setup.
The workflow and 1x audit hit their timeouts. One isolated 1x audit
reached display setup in 2.9 s. Single launches immediately after
rebuilding reached it in 90.9 and 96.0 s. Two subsequent launches of
the same build took 3.7 and 2.0 s. The loaded local
module count rose from 140 to 173 during startup. GTK reported
missing monitor information. The cause of the variation is unknown.
Startup time is excluded from the gesture timings below.

The Windows build with Lua enabled and AI and OpenCL disabled compiled
separately. The control checks used the AI and OpenCL capable build with
Lua disabled, CPU processing and generated inputs. No service, system file
dialog, tether, third-party script, physical trackpad, screen reader
or macOS graphics path was exercised.

#### Restoring comparable gesture inputs

The earlier count of 32 changed exports compared edits created by pointer
events on different canvas sizes and wheel geometries. The current test
uses a 1440 x 913 window for editing to restore the 1136 x 637 canvas.
It maps the old color target to the new wheel and asserts the resulting
Midtone hue of 119.04 degrees and chroma of 0.0583 before saving.

Widening the scrollbar gutter reduced the curve graph's inner width
from 272 to 262 pixels. With integer input as a percentage of the
whole widget, the Luma point moved from x = 0.20956 to 0.20611 and
the Red point from 0.56985 to 0.57252. That changed 14 exports.
The regression now drags between normalized graph positions,
excluding the fixed margins. It verifies the two points at
(0.20956, 0.33525) and (0.56985, 0.44669). The test compares the
exports without rewriting parameters or resampling pixels.

The rating check used the idle two-star filmstrip display, the hover
state and a click on the fifth star. Moving back over the thumbnail
showed the new value. Both scales also accepted clicks on all five
viewer stars in order. The viewer uses 11-pixel stars in `#aaaaaa` on a
17-pixel pitch. The hit area extends past the outer symbols. Clicks at
x = 1380 and 1472 selected one and five respectively. A double-click on
five left it selected. A separate click on five cleared the rating.
The color square opened a separate menu. No change to
the image pixels was observed after the notification cleared.

The supplementary runs checked mouse and keyboard changes on the
viewer, browser, import and export sliders. At each density, 21 range
readings matched the ATK values. The color popover rejected malformed
hex input and applied `#b54c6f`. Canceling a second color kept the first.
Undo and Redo restored the corresponding framed photo pixels exactly.
The dialog checks opened all 11 settings pages, three import states,
recipe naming, metadata, destination, format and font menus. JPEG quality moved from
95 to 94 (Left), 95 (wheel), 96 (smooth scroll) and 83 (typed).
The accessible values agreed at each stop. Cull similarity moved from
75 to 76, 77 and 76. The checks included rating targets in both browser
layouts, the parametric mask handles, Retouch preview levels, Fill Light,
Contrast Equalizer, Color Zones, keyboard shortcut settings, color and
font popovers, metadata, date navigation and export recipes. A mask
boundary stepped from 0.180392 to 0.184314. Fill Light reached 0.57,
and undo and redo restored the corresponding viewer pixels exactly.

The Focus crop followed a Navigator click and returned to the center
at (1800, 1200). At both scales the minus and plus controls took the
crop from 100% to 75% and 125% respectively. The loupe returned each
to 100%. At 2x the settled 50% frame used scale 0.5, the 100%
frame used scale 1, and 200% magnified a smaller full-resolution region.
A snapshot taken 1.04 seconds after changing the zoom with grain enabled
still showed a busy pipe in one run. Checking the finished frame matters.

The 3-Way keyboard check entered 117.50 degrees, reopened the numeric
popover and verified the bounds of the text against the entry's clipping
rectangle at both scales. Undo returned to 1.00 and redo restored 117.50.
In Retouch, the automatic preview levels differed slightly with sampling
resolution. Grabbing the middle handle at 54% of the control and dragging
to 56% produced 0.57 at both scales after the end margins and step.
A press halfway across the control could pick a different handle.

Replaying the gestures for all 57 exports produced the same 7,469,080
RGB8 pixels as Visual52, including the 32 previously different exports.
The digest over filenames and decoded values was
`4bca976fbc4622e3d9b02f10ca21cb10cce6c9ccc9d632a99e5a8cda34b5f5d0`.
All five synthetic source files and import copies matched their input
hashes. The workflow tests covered failure, retry, skipped outputs, mask transfer
and protection of originals. A separate 500-image
test in the optional panel layout imported and grouped the generated
collection, stopped and restarted grouping and checked the comparison
view. Window captures now request a layout pass and reject blank frames.
The upgrade check reopened the previous layout and retained the
customized shortcut.

In the Windows check after the release timing change, the 500-image test
passed 376 checks. The workflow test on a 2x backing surface passed 367.
Reopening Filters and Sort produced the same decoded menu pixels each
time. A further 50 unit tests passed, including six preset and mask
tests run with test-only Windows entry points. The upstream integration
fixtures were unavailable. All pixel comparisons here used synthetic data.

A separate CPU export check used a 3600 x 2400 DNG. Each comparison
counts pixels with a change in at least one decoded RGB channel.

| Adjustment | Changed pixels |
| --- | ---: |
| Shadow, Midtone and Highlight, independently | 8,639,993 / 8,640,000 / 7,900,750 |
| Saturation arc, lightness arc | 5,616,338 / 8,640,000 |
| Fine Grain | 7,786,757 |
| Profiled denoise, then Impact from 50 to 32.5 (strength from 1.00 to 0.65) | 8,245,629 / 6,155,264 |
| One circular dust correction | 26,147 in a 187 x 188 bounding box |
| Auto Exposure, HDR and White Balance, independently | 8,640,000 / 8,639,999 / 4,865,279 |
| Auto Levels | 8,629,323 |
| Sharpening Amount from 0 to 160 | 5,446,220 |
| Threshold from 1 to 2 or from 1 to 1.1 at Amount 160 | 3,876,513 / 659,829 |
| Halo Suppression from 0 to 1, then 1 to 100 | 370,513 / 3,222,133 |
| Radius from 0.8 to 0.85 | 2,512,944 |

A separate run used the [viewer controls](../../src/gui/studio_layers.c)
to create both kinds of layer. Both started neutral. Adding 1 EV changed
all 8,640,000 pixels of the filled layer and none of the empty layer.
Undo returned to the original pixels. The ellipse in the Dust Removal
menu changed 21,558 pixels inside a 160 x 188 rectangle. Undo restored
the original and redo restored the repair. An initial comparison placed
the stroke at slightly different source positions after rounding pointer
coordinates to whole pixels. With matched coordinates, the 1x and 2x
repairs had identical stored geometry and decoded output.

Each automatic adjustment also returned to the starting pixels with
one Undo. Redo reproduced the adjusted pixels. In a separate 768 x 512
neutral ramp test, reducing exposure by two stops lowered mean RGB8
luma from 107.0 to 44.7. Auto Exposure brought it back to 96.3.
Starting two stops over, it moved from 180.7 to 141.4. With Shadow at
-50, the HDR adjustment moved luma from 98.5 to 106.9. The average
per-pixel spread between the highest and lowest channel fell from 40.1
to 17.9 with a cool cast, 21.8 to 2.8 with a warm cast, 19.5 to 2.3 with
green and 17.8 to 5.1 with magenta. The reference spread was 0.09.
These bounded adjustments can leave a visible residual cast or exposure
offset.

Returning from the three wheel gestures, restoring grain, undoing
denoise strength and enable, undoing dust and undoing Auto Levels all
matched their reference renders exactly. Sharpening undo checks
also matched the preceding state for Threshold, Halo Suppression,
Radius and Amount. Both compared copies of the
synthetic DNG retained SHA-256
`f4d26c42581ed26da930451dbf62c8ab069724ea28fbe78c6dc97c48983fbccb`.
The Clarity method test changed 6,303,645 RGB pixels going from Natural
to Broad and 5,180,017 going from Natural to Fine. Both returns to Natural
were exact. A sampled Dehaze color differed from Auto at 6,933,041 pixels.
Undoing the manual swatch restored the earlier render exactly.

A separate test at both scales set Dehaze to 0.4, clicked the swatch
and entered `#82734c`. Shadow Tone stores the relative components,
so the displayed swatch became (1, 0.884615, 0.584615). This changed
6,971,450 of 8,640,000 exported pixels. Undo and switching back to Auto
each restored the original RGB export. Redo restored the custom export.
The five outputs matched across the two scales. On-screen comparisons
after undo and redo differed by up to one 8-bit level per channel.
These numbers establish that the controls affect the saved output.
They do not measure visual quality or compatibility with another renderer.

#### Continuous adjustments in the revised Fit view

The previous 2x Highlight run had a 115.9 ms maximum changed-frame
interval. Changing the fit dimensions alone left a 98.4 ms maximum.
In another run, with the concurrent preview paused, an Exposure job took
75.4 ms, including 51.3 ms replacing about 432 MB of buffers. A Highlight
job took 55.8 ms, including 43.3 ms replacing a 384 MB buffer.
The [preview cache](../../src/develop/pixelpipe_cache.c) now favors cold
buffers of matching size. A separate trace found two final Highlight
renders spending 39.8 and 40.9 ms each freeing seven invalid buffers
(455,774,784 bytes per render). The full pipe now reuses invalid storage
of exactly the required size through release. The render still computes
all new output pixels. The last line and valid cache hits remain protected.

The cache can postpone reclamation only below 75% of its allowance and
with at least 6,000 MiB available. An explicit trim still releases memory.
Multiplying a 32-bit unsigned long by 6,000 on Windows made the old limit
1,904 MiB. Comparing in MiB avoids that overflow. Both Windows builds
passed 13 isolated checks, including 5,999, 6,000 and 6,001 MiB, a cache
exactly at 75%, a zero allowance, preview, explicit trim and ordinary processing.
The test also checked buffer identity, valid contents and subsequent reclamation.

The [fitted preview](../../src/develop/develop.c)
uses quarter-step reductions and can supply the scopes directly during a
drag, at most ten times per second. The ordinary preview remains available
for sample and picker work and if the draft misses the update window.

The [renderer](../../src/develop/pixelpipe_hb.c) tags a frame with the
revision it processed. On release, the [viewer](../../src/views/view.c)
can retain its last visible frame until the correct edit arrives. The
test compares input, applied module parameters and samples taken at
viewer paint. A thumb redraw or a repeated photo does not count as a
changed frame. A draft with the correct final value can arrive before
the final full-quality frame. Release measures the time to full quality.

The temporary Fit output uses a target of 190,000 pixels while grading,
or 150,000 with spatial detail processing. The 1059 x 706 and 2118 x 1412
views each produced a 529 x 353 draft in the grading tests. A separate
comparison on a synthetic mountain scene showed steps along the ridges
with nearest-neighbor scaling. Applying bilinear interpolation directly
across the high-density canvas could take 82 ms per draw. Extending edge
samples reduced that to 11–14 ms. The [Cairo presenter](../../src/gui/presenter_cairo.c)
instead smooths into a reusable surface twice the size of the draft in
each dimension and displays that within the original viewer clip.
The buffer holds about 3 MB in this test. Every draw uses the current
frame in the current display encoding.

Rounding 1059 down to a 529-pixel draft originally left one logical
pixel of background at the right while dragging. Extending the last
sample into the fractional remainder kept all four edges at their
settled positions in both Exposure and Highlight at both densities.
The draft still loses fine texture. Check critical detail after
release or at 100%, which does not use this reduction.

The [earlier drag regression](#continuous-drag-regression) supplies
the 24 MP synthetic DNG, four CPU threads and pointer travel. Both
runs below used the same Fit dimensions at each scale. Each drag
lasted three seconds. At 1x each control had nine drags across three
launches per build. At 2x each had three drags per build. First change
and release are medians. The gap column gives the median, 95th
percentile and maximum interval between changes in the photo.

| Scale | Control | Buffer reuse on release | Changes/s | First change, ms | Gap, ms | Release, ms |
| --- | --- | --- | ---: | ---: | ---: | ---: |
| 1x | Exposure | Before | 37.7 | 46.4 | 32.0 / 37.1 / 67.4 | 110.3 |
| 1x | Exposure | After | 37.8 | 46.0 | 31.8 / 37.0 / 68.6 | 74.1 |
| 1x | Highlight | Before | 54.6 | 58.8 | 16.8 / 33.1 / 51.3 | 77.4 |
| 1x | Highlight | After | 55.5 | 58.6 | 16.8 / 32.7 / 50.3 | 49.5 |
| 2x | Exposure | Before | 39.5 | 74.7 | 22.7 / 44.9 / 63.7 | 499.1 |
| 2x | Exposure | After | 39.6 | 76.1 | 22.9 / 45.3 / 49.7 | 428.6 |
| 2x | Highlight | Before | 44.4 | 59.8 | 20.7 / 27.3 / 48.0 | 350.5 |
| 2x | Highlight | After | 43.7 | 59.1 | 21.1 / 27.6 / 47.7 | 305.6 |

An initial three-drag trial showed the 1x Highlight median rising
from 65.9 to 77.7 ms. The nine repetitions reproduced the slower result
before the cache change. Afterward, the final frame ID appeared between
41.2 and 86.9 ms after release. In the 86.9 ms case, another full-size
frame had the same edit timestamp and sampled photo hash at 51.6 ms.
Counting that earlier frame would leave the median unchanged.

The separate preview can finish after the viewer. Waiting for both
in the 1x tests took a median of 86.9 ms before and 91.5 ms after for
Highlight, and 144.3 and 139.9 ms for Exposure. At 2x, the viewer
accounted for almost all the wait. The small differences during the
drag are within the variation of these short trials. No older frame
replaced a newer one. After redo, the full-quality viewer hashes
matched in all 24 drags on the revised build.

A separate diagnostic build recorded GTK input and Cairo paint times.
For each changed photo frame, the test converted pointer positions to
the module's storage precision and found the latest move to that value
before the frame was published. This includes the delay while a slider
write waits for its timer. Reading the revision only at the next pointer
event can miss a write that happened between events. All 1,605 changed
frames in 12 drags matched. None of the new frames after release showed
an earlier value.

| Scale | Control | Matched frames | Pointer to paint, median / p95 / worst in ms |
| --- | --- | ---: | ---: |
| 1x | Exposure | 339 | 39.4 / 50.1 / 58.9 |
| 1x | Highlight | 500 | 23.6 / 32.8 / 43.4 |
| 2x | Exposure | 371 | 44.6 / 48.7 / 61.2 |
| 2x | Highlight | 395 | 20.2 / 27.0 / 30.6 |

These measure software delivery through paint. Input hardware latency
and monitor scanout remain unmeasured. On the 2x runs, the median wait
from release to a draft with the final value was 38.2 ms for Exposure
and 19.3 ms for Highlight. The full render followed separately.

The Windows repeat before the release timing changes used the same
24 MP input, four CPU threads
and three seconds per gesture. The first two rows use nine drags each.
Each other row uses three. A 2x backing surface retains 1585 x 1131
logical pixels. The 192 DPI test instead doubles the interface dimensions
on a 1x surface. Both produce a 2118 x 1412 photo at full quality.
The same fractional pointer travel rounds to different physical pixels
on the two rails, so compare exports only at equal saved values.

| Display | Control | Changes/s | First change, ms | Gap, median / p95 / max in ms | Full quality after release, median ms |
| --- | --- | ---: | ---: | ---: | ---: |
| 1x | Exposure | 37.3 | 40.9 | 32.3 / 35.7 / 84.5 | 73.1 |
| 1x | Highlight | 55.7 | 61.3 | 16.7 / 32.6 / 36.9 | 39.0 |
| 2x backing | Exposure | 37.6 | 51.7 | 32.1 / 38.2 / 53.9 | 399.0 |
| 2x backing | Highlight | 54.8 | 59.3 | 16.8 / 32.8 / 36.5 | 270.0 |
| 192 DPI | Exposure | 53.8 | 62.9 | 16.9 / 33.3 / 53.5 | 396.0 |
| 192 DPI | Highlight | 57.1 | 53.7 | 16.8 / 19.4 / 34.2 | 268.6 |

All 30 final viewer samples matched redo. The 84.5 ms gap included
several repaints of the same photo while input and thumb updates
continued. In a separate 18-drag trace, the 2,581 changed frames all
matched an input value and none went backward in revision. No new
paint after release showed a prior value. On a 2x backing surface,
the median delays from the matching pointer movement to a changed
photo were 34.1 ms for Exposure and 24.4 ms for Highlight. The first
correct draft after release arrived at medians of 23.3 and 15.7 ms
respectively. It was still a reduced image until the full render arrived.

For the six 24 MP CPU export comparisons, Exposure ended at 1.540 EV
on both 1585-wide windows and 1.476 EV on the 3170-wide window.
Highlight ended at 60 in each. The test read each saved parameter
before comparing the dragged result with the matching typed result.
All six comparisons were identical in decoded RGB8. The source,
copies and saved edits retained their hashes.

The [progress label](../../src/control/control.c) waits for a continuous
busy interval and an unchanged frame for 600 ms while editing a loaded
image. Holding each slider still before releasing it showed no progress
label during the drag or release at either scale. Two deliberate 970 ms
delays produced the label after 601.5 and 610.7 ms. Longer undo and redo
renders can still show it.

Lifting and pressing again eight times across both scales and both
controls gave a median of 34.7 ms and a maximum of 52.0 ms to the next
changed paint. Actual lift intervals were 95.1 to 101.9 ms. The longest
gap within an uninterrupted segment of these trials was 55.4 ms.
Undo restored the starting values and changed the image. Redo restored
the full-quality viewer hash from before undo.

One continuous 1x drag and a drag interrupted by two lifts ended
at 1.540 and 1.539 EV respectively. Each press starts from a rounded
stored value. The compact field displays 1.54 for both. Comparing these
distinct values changed 1,780,064 of 24,000,000 pixels by at most one
level per 8-bit channel. At 2x both gestures produced 1.476 EV. All four
Highlight gestures ended at 60 with Exposure at -1 EV. Typing the four
distinct settings independently reproduced all eight gesture exports
pixel for pixel at 6000 x 4000. All ten synthetic DNG inputs and copies
and twelve edit files retained their original hashes.

#### Releasing a fitted adjustment

The [slider controller](../../src/gui/studio_tools.c) ignores repeated
horizontal coordinates during a drag. A repeated motion could postpone
the next actual change by resetting the write timer. Releasing still
flushes the last pending position, even if it arrived in the last 16 ms.

For fitted grading above two million viewport pixels, the 110 ms timer
now sets a maximum wait for the last draft. Once the published frame
matches both the requested revision and the selected image, rendering
can proceed at full size. The check does not wait for the frame mutex.
On smaller views the release starts the full pass immediately. A draft
already in flight can stop at the next module boundary.

Pressing again during a large full-quality render can interrupt
[CPU processing](../../src/develop/pixelpipe_hb.c) between 64-row bands
of color calibration, sigmoid, output conversion and their eligible
matrix transforms. This requires a tile-safe stage with matching input
and output geometry and no overlap. Whole-image illuminant detection
and in-place transforms stay intact. Interrupting a banded stage
invalidates its partial output. The renderer never publishes it.
Exports do not use the reduced preview or this interruption path.

Using the same Windows build options and four CPU threads, three
3-second drags per control gave the results below. Release measures
the first paint of the settled full-size image. It excludes remaining
work in the separate preview pipeline. Each gap counts the time between
changed photos while the pointer is down. The table reports the median,
nearest-rank p95 and worst gap, including changes of direction. With
three releases the p95 is the maximum.

| Display | Control | Previous median release, ms | New releases, ms | Gap, ms | Changes/s |
| --- | --- | ---: | --- | --- | ---: |
| 1x | Exposure | 77.2 | 69.6, 68.1, 67.9 | 28.8 / 47.9 / 53.0 | 37.5 |
| 1x | Highlight | 40.4 | 37.8, 38.2, 39.0 | 16.7 / 32.5 / 35.2 | 55.9 |
| 2x backing | Exposure | 392.4 | 311.4, 307.7, 306.7 | 27.6 / 44.9 / 67.2 | 37.7 |
| 2x backing | Highlight | 269.9 | 180.2, 170.2, 184.8 | 16.9 / 33.6 / 36.6 | 53.8 |
| 192 DPI | Exposure | 390.9 | 321.8, 297.0, 313.6 | 17.0 / 33.3 / 51.9 | 51.7 |
| 192 DPI | Highlight | 268.2 | 183.9, 177.6, 177.8 | 16.8 / 34.0 / 51.6 | 53.4 |

For the 2x Exposure comparison the median gap fell from 31.9 to
27.6 ms, while p95 rose from 37.7 to 44.9 ms. The 67.2 ms interval
included a reversal. The pointer went from x = 55 to 54 and back on
the track, and the intervening viewer frame repeated the same pixels.
The longest gap outside either reversal was 61.8 ms. These are short
runs on generated data. They do not establish uniform frame pacing.

All 18 settled viewer images matched their previous SHA-256 hashes
and their own redo after undo. Six dragged 6000 x 4000 CPU exports
matched three separately entered reference edits pixel for pixel.
All eight input files and copies and ten saved edits kept their hashes.

A separate instrumented run on the 2x backing surface repeated six
drags per control. It buffered trace output in memory until all twelve
drags finished. The full-render start delay fell from 111.7 to 20.2 ms
for Exposure and from 110.4 to 9.3 ms for Highlight. Median CPU render
times were 270.0 and 146.7 ms. Painting added 18.8 and 19.2 ms.
Color calibration took 135.1 ms on the Exposure pass. Median sigmoid
and output conversion times were 70.0 and 48.1 ms on Exposure and
72.2 and 53.7 ms on Highlight. These are separate medians.

Combining the three comparison drags with the six instrumented ones
per control at 2x gave these measures in milliseconds. With nine
releases, nearest-rank p95 is again the maximum.

| Control | First change, median | Gap, median / p95 / worst | Full release, median / worst |
| --- | ---: | --- | --- |
| Exposure | 49.6 | 28.7 / 39.3 / 67.2 | 308.6 / 315.1 |
| Highlight | 62.6 | 16.9 / 33.9 / 47.9 | 177.7 / 184.8 |

In the six detailed runs all 679 changed Exposure frames and 962 changed
Highlight frames matched an input. No newly painted frame went backward
in edit order or showed a previous value after release. The worst
Exposure gap in that set was 66.8 ms outside a reversal.

An earlier diagnostic run wrote every input, render stage, publication
and paint to disk while dragging. Two gaps reached 257.2 and 351.7 ms.
During those intervals even input events and stage logs stopped for
223.5 and 315.3 ms. Neither pause recurred with the same trace held in
memory. Synchronous logging is a possible contributor. That observation
does not identify the cause of either stall.

In two further tests, lifting and pressing again twice per gesture
gave 32 re-grabs across 16 drags. The longest pause before pressing again
was 286.2 ms. The longest time from renewed input to a changed photo
was 47.9 ms on Exposure and 49.1 ms on Highlight. Excluding time with
the pointer up, the worst gaps within these drags were 70.0 and
49.7 ms, respectively. The 24 variable-delay re-grabs interrupted five
color calibration passes, two sigmoid passes and two color transforms
between bands.

The 16 saved states contained four Exposure values of 1.539 EV, four
of 1.540 EV, two Highlight values of 59 and six of 60, with Exposure
at -1 EV in the Highlight trials. Both positive Exposure values display
as 1.54 in the compact field. All 16 stored parameters matched the
corresponding typed floats, and all 16 full-resolution RGB8 exports
matched the four typed exports. The two Exposure settings and the two
Highlight settings produced distinct outputs. Six DNG inputs and copies
and 22 saved edits retained their hashes.

#### Repeat measurements after the hint change

The same release scheduler ran another three drags per control and
display after the tooltip correction. At 2x the three Exposure releases
took 317.4, 305.5 and 311.4 ms. Highlight took 186.8, 175.6 and 188.1 ms.
Pooling both sets of three with the buffered trace runs gives the
following results. Each release counts once. The gap distribution
includes every pair of successive changed images within the same drag.
Times are in milliseconds.

| Display | Control | Drags | Changed images | Gap, median / p95 / worst | Full release, median / worst |
| --- | --- | ---: | ---: | --- | --- |
| 1x | Exposure | 11 | 1249 | 29.4 / 37.0 / 57.7 | 69.6 / 74.6 |
| 1x | Highlight | 11 | 1828 | 16.8 / 33.0 / 50.6 | 39.2 / 41.2 |
| 2x backing | Exposure | 12 | 1361 | 27.1 / 39.5 / 67.2 | 309.3 / 317.4 |
| 2x backing | Highlight | 12 | 1921 | 16.9 / 34.0 / 47.9 | 178.9 / 188.1 |
| 192 DPI | Exposure | 9 | 1399 | 17.0 / 33.6 / 53.0 | 318.9 / 326.5 |
| 192 DPI | Highlight | 9 | 1473 | 16.8 / 33.8 / 51.6 | 177.8 / 183.9 |

For all 64 drags, Undo returned to the starting value and changed the
image. Redo and the original settled frame both matched the corresponding
viewer digest from before the scheduling change. All six full-resolution
CPU outputs from this repeat matched separately typed edits. The 1x
viewer could paint before the separate preview pipeline finished. In the
last three runs the latter finished up to 67.7 ms later for Exposure
and 59.1 ms later for Highlight. The 2x difference was at most 0.1 ms.

#### OpenCL startup and steady operation

The [desktop startup path](../../src/common/darktable.c) initializes
OpenCL in the background. A separate Windows test on an RTX 3090 waited
for OpenCL before the first input, using the same generated 24 MP DNG,
four CPU threads and a populated kernel cache. Each row contains three
3-second drags. The log confirmed GPU processing of Exposure or Highlight
on every release. These runs included detailed stage logging and use a
different processing backend from the CPU comparison above.

| Display | Control | Changed images | Gap, median / p95 / worst (ms) | Individual full releases (ms) |
| --- | --- | ---: | --- | --- |
| 1x | Exposure | 336 | 24.9 / 49.9 / 64.0 | 43.3, 36.2, 42.3 |
| 1x | Highlight | 493 | 16.8 / 33.3 / 35.5 | 29.6, 47.1, 46.9 |
| 2x backing | Exposure | 335 | 25.2 / 48.3 / 68.4 | 138.8, 124.1, 126.1 |
| 2x backing | Highlight | 488 | 16.8 / 33.8 / 53.5 | 97.9, 141.1, 138.7 |

Starting the 2x test immediately allowed the first Exposure drag and
its undo and redo to finish before OpenCL initialization. That release
ran on CPU and took 377.2 ms. The next two used the GPU and took 140.7
and 108.9 ms. The first session also compiled the OpenCL kernels into
an empty cache, which a later session reuses. The longest gap in this
run was 85.2 ms during the third Exposure drag, after OpenCL was ready.
In it, one complete GPU pass published its frame, but the next edit
arrived after the last stage check. The [image job](../../src/develop/develop.c)
then restarted without the finished signal, so nothing redrew that
frame. The following pass finished 18 ms later. The next paint started
29 ms after that. The job now queues a redraw when it restarts after
publishing.

Three further 2x sessions with a warm kernel cache ran after that
change. The worst Exposure gaps were 56, 49, 50, 59, 49, 50, 73, 49
and 51 ms, compared with 77, 61 and 65 ms in the warm session before it.
Highlight gaps ranged from 35 to 65 ms. Three CPU sessions gave 52 to
65 ms on Exposure and 39 to 65 ms on Highlight. These ranges match the
earlier CPU runs. Release times did not change. The 73 ms gap and the
29 ms paint delay remain unexplained.
The three Highlight releases took 95.7, 112.3 and 110.4 ms, with a
worst gap of 38.5 ms. The saved history entries matched the 2x run
that waited for OpenCL. The application does not delay input for GPU
initialization.

The same immediate-start check at 1x and 192 DPI also used the CPU
on the first release. Across all five sessions, each of the 30 drags
changed the image on undo and reproduced the settled digest on redo.
All eight saved drag exports tested with OpenCL matched the corresponding
typed edits with OpenCL, pixel for pixel. Compared with CPU output, 1,348
to 1,511 of 24 million pixels differed by one 8-bit level at most.
The source files, imported copies and saved edits kept their hashes.

### Earlier control audit after Visual52

The comparison point was the local Visual52 source tree
`1a9ed85a22fd531917ccb114fbf0dd16a01412ee`. This UI pass keeps the
processing parameters and existing history format. Layout version 3
stores disclosure, pin and position choices separately from edits.
For a visual rollback, use the earlier source with its own isolated
profile. Keep the matching test fixtures and saves separate.

Set `DEVELOP_AUDIT_DRAWERS=1` in the environment of the
[desktop validation command](Source.md#desktop-validation) to add
`controls` and `controls-2x` runs. The [test](../../src/tests/develop_studio.c)
selects entries through All Tools, scrolls the drawers, changes notebook
pages and opens child sections. It also opens utility panels in both
editor and library layouts. Normal Studio tests use
`DEVELOP_AUDIT_CONTROLS=check`. Use `1` instead for a trace of bindings
and renderer calls. A mapped widget is counted once per instance.
Repeated rows and transient windows can contribute many instances.

The [auditor](../../src/gui/studio_surfaces.c) checks the surface style,
unconverted widget types, cell renderers, icons, open combo popups,
accessible range names and values, and missing paint callbacks. Its
negative test identified an injected stock scale, calendar, checkbox
cell and unregistered focusable widget. These checks do not verify exact
typography or gesture behavior.
The audit cannot cover every combination of image metadata, external
plugins, hardware or system dialogs.

| Windows Release, generated inputs | 96 dpi | 192 dpi |
| --- | ---: | ---: |
| Drawer entries | 106 | 106 |
| Drawer states including scroll and tab changes | 192 | 192 |
| Additional utility panels | 22 | 22 |
| Bound widget instances | 27,120 | 27,120 |
| Reported fallbacks | 0 | 0 |

The rating strip and preview captions share the same drawing and click
targets in the alternate panel layout. At both scales, selecting a fourth
star, setting three stars on the first thumbnail, and setting and clearing
five stars on the second thumbnail left three stars on the first image.
A separate synchronized pan test measures both preview interiors, including
the edges of the synthetic disk. One scanline through a flat area could
remain identical even when both previews moved. The test also checks the
centered and repeated views byte for byte.

The inspector measured 304 logical pixels on a 1585 x 1131 logical canvas.
At 192 dpi the top bar, viewer strip, tab strip, histogram and Layers
ended at y = 170, 226, 238, 480 and 532. The browser began at 1992.
Exposure and High Dynamic Range occupied header intervals [645, 697) and
[906, 958). The eight row centers were 730, 778, 826, 874, 994, 1042,
1090 and 1138. Each row measured 24 logical pixels. Pixel checks found a
126 x 2 rail from x = 99 to 225, a 14 x 10 handle and a 40 x 18 field
at x = 240. The label ink ended within one device pixel of x = 80 logical.
The sampled colors matched the specified panel, text, icon, accent,
separator, rail, thumb and field values. These checks used a Windows
DPI override and the supplied reference measurements.

The source inventory excludes tests, third-party code, Lua and standalone
chart utilities.

| Call sites in desktop sources | Visual52 | Revised | Surface |
| --- | ---: | ---: | --- |
| Generic scales | 5 | 0 | Develop range |
| Toggle and combo cells | 19 + 3 | 0 | Drawn marks and option list |
| Color and font buttons | 11 + 1 | 0 | Color wheel and font picker |
| Expanders, calendar, sidebar and generated file button | 3 + 1 + 1 + 1 | 0 | Disclosures, date grid, settings tabs and path field |
| Combo and spin input hosts | 12 + 37 | 12 + 36 | Develop options, steppers and value entry |
| Platform file and folder pickers | 24 | 27 | Operating system |

The last two rows still use GTK for input and OS integration. The 25
gradient-slider references include declarations and definitions. Retouch,
Relight and mask controls keep the range data and use the replacement
renderer. The source counts describe API occurrences across the main
desktop sources. They do not count unique buttons on screen.

A separate interaction run bound 2,373 widgets at each scale, with
no detector alerts. It exercised the import options, export recipes and
metadata, calendar navigation, shortcuts, preferences, watermark font
entry, color swatches, undo and redo. The bundled example watermark
requested fonts that were unavailable and the SVG renderer substituted
Sans. This affected the example artwork.

The alternate import list initially triggered two icon checks. GTK
stores a transparent placeholder in each inactive sortable header.
The column button now uses Develop's sort symbol in this slot. Active
headers use the ascending and descending chevrons. A focused test at
both scales clicked the filename column twice and captured both
indicators. Each run bound 319 widgets with zero alerts. Both selected
files matched their sources and the pre-existing file was unchanged.
The [workflow test](../../src/tests/develop_workflow.c) now checks
both directions and treats any detector alert as a test failure.
The complete alternate-layout workflow passed 365 assertions and
reported no fallbacks among 5,842 bound widgets.

In a separate run with the three requested layouts and 659 bindings
per scale, wheel, smooth and arrow events each moved zoom by 0.02
stops and grid thumbnails by 5 pixels. Import thumbnail sizing used
the same wheel increment. JPEG quality went from 95 to 94, 95, 96
and a typed 83. Cull similarity went from 75 to 76, 77 and back to
76. The accessibility values tracked the changes at both scales.

Clicking each wheel separately changed the corresponding module control
and the rendered viewer at both scales. The upper wheel changed power,
the lower left changed lift and the lower right changed gain. After
undoing those edits the 1141 x 736 test region and its 2x counterpart
matched the starting image exactly. Independent controls for Distance
and Tone Bias remain available from the two section menus.
The editor test set Distance to 0.60 and Tone Bias to 37, checked both
module parameters and undid the custom bias.

At both scales, dragging a mask edge reached 0.180392. Right advanced
it to 0.184314, Tab selected the next boundary and Enter opened its
numeric editor. The Retouch preview midpoint reached 0.56 and Fill
Light (Relight) reached 0.57. In the 1x viewer sample, the mask drag
changed 739,977 pixels and the Fill Light drag changed 271,430.
Undo and redo restored the two Fill Light samples exactly.

#### Continuous drag regression

The Visual52 and first revised Windows builds used a synthetic 24 MP DNG,
four CPU threads, a fitted viewer and three 3-second pointer drags per
tool. The probe compared sampled image pixels after each Cairo paint.
It counted a changed image separately from a repainted slider. Full
settle means the first paint at the expected size with the final frame
ID and pixel sample. This excludes the later test stability wait.
The gap column shows the median, 95th percentile and maximum interval
between changed frames. Release uses
the median time from pointer up to full settle. At 1x the fitted photo changed
from 1261 x 840 to 1252 x 835 with the new layout. At 2x it changed
from 2522 x 1681 to 2505 x 1670.

| Build | Control | Changed frames/s | Gap, ms | Release, ms |
| --- | --- | ---: | ---: | ---: |
| Visual52 1x | Exposure | 31.8 | 32.8 / 51.6 / 83.3 | 129.9 |
| Visual52 1x | Highlight | 51.6 | 17.0 / 34.6 / 62.5 | 76.5 |
| Revised 1x | Exposure | 33.2 | 32.4 / 50.9 / 91.3 | 133.2 |
| Revised 1x | Highlight | 53.2 | 16.8 / 34.7 / 68.2 | 65.9 |
| Visual52 2x | Exposure | 27.6 | 31.7 / 63.1 / 84.7 | 578.2 |
| Visual52 2x | Highlight | 31.6 | 26.6 / 43.5 / 118.0 | 393.2 |
| Revised 2x | Exposure | 28.9 | 31.5 / 56.5 / 74.0 | 564.8 |
| Revised 2x | Highlight | 32.1 | 26.4 / 44.4 / 115.9 | 387.5 |

The pointer driver allowed for a half-handle width of 7 pixels at 1x
and 14 at 2x. An exploratory run using 7 pixels at both scales ended
at +66 instead of +60 for Highlight and was excluded. The compared
runs ended at +60 in both builds, with Exposure ending at +1.54 EV at
1x and +1.48 EV at 2x due to pixel rounding.

A second 1x run gave 32.8 and 52.0 changed frames/s. The corresponding
95th percentile gaps were 49.4 and 34.4 ms. These are short runs. Small
differences between builds are within the observed run-to-run variation.

All 12 revised final images matched their redo hashes. Frame IDs never
went backward. Three interim images painted after release at 1x and
eight at 2x, all within 64 ms. These can include a fitted preview of
the final value. The probe cannot distinguish that case from an older
edit using image size and frame ID alone. The longest gap was 116 ms
and a full render could still take over half a second at 2x.

#### Export comparison

The baseline's 57 saved settings were replayed on the same generated
inputs through the Windows CLI. All 7,469,080 decoded RGB pixels matched
the baseline. The SHA-256 over ordered output names, a zero byte after
each name and their RGB8 values was
`4bca976fbc4622e3d9b02f10ca21cb10cce6c9ccc9d632a99e5a8cda34b5f5d0`.
The five inputs and imported copies retained their original hashes.

A second pass recreated edits using GUI gestures. Against Visual52, 25
exports matched exactly and 32 differed. The changed pixels totaled
757,571 of 7,469,080. The mean absolute difference over all RGB values
was 0.337 on a 0 to 255 scale. Recorded settings showed different brush
coordinates, a different wheel hue and a small picked-color change after
perspective correction. Two runs with the revised controls matched each
other on all 57 exports. The replay result for the same saved edits
cannot establish the same effect for gestures after a layout change.

The first process after the final relink reached the display profile
check about 94 seconds into startup. The next launch reached the same
check in 4 seconds. These are startup observations, separate from the drag
measurements. The test display reported no physical monitor or
calibrated profile and used sRGB. These measurements do not test hardware latency,
the system file chooser, a screen reader, optional Lua or map plugins,
tethering, OpenCL execution, or the macOS presenter.

### Earlier rendered controls and saved settings

A 1585 x 1131 window with a generated landscape DNG showed the 304 px
inspector, metadata line and lower browser. At 2x the 24 px rows measured
48 device pixels, the fields measured 80 x 36 and the Focus frame scale
was 1.0. The filmstrip stayed below the viewer at 1590 x 734 and
1450 x 940. Explicit right placement persisted through a resize to
1585 x 1131. Fresh and upgraded profiles both opened with the filmstrip.
A separate pass opened 32 processing drawers and identified 98 visible
single-value sliders. Conditional pages and every third-party tool were
not exhaustively exercised.

On a synthetic 18-patch DNG ramp, the previous image Highlight mapping
at +50 lifted a middle patch while lowering a brighter patch. The new
mapping and a full-opacity filled layer gave identical RGB8 pixels for
all 13 pairs of baseline, individual -50 and +50 settings and resets.
Highlight +50 left the eight darkest patch means unchanged. White +50
changed only the four brightest. All four controls moved in the expected
direction on both paths. The bands overlap. Other active edits can change
which tones enter a band. Fourteen CPU versus mixed OpenCL exports also
matched exactly on this ramp. The GPU ran the image HDR kernel and the
layer ran on CPU.

A brush across the ramp limited the effect of all eight signed HDR edits
to rows 259 through 317 of 576. Undoing a White reset reproduced its +50
export. Redoing the reset restored the original pixels. The masked
Highlight adjustment survived navigation. All 16 renders used generated
inputs. The original and imported DNG digests remained equal.

Separate 4000 x 3000 DNG exports distinguished monochrome, Fine and Broad
clarity, the three grain responses and Local and Fixed defringe. Eight
undo, redo or return comparisons matched pixel for pixel. Preset clicks
now use separate history gestures. A style brush affected a bounded area,
three-way edits changed output and sampling a dehaze shadow changed the
saved correction. A session reference changed the target's colors and the
matched pixels survived navigation. None of these checks tests another
editor's rendering.

### Continuous adjustments

The [slider path](../../src/gui/studio_tools.c) coalesces pointer motion
and flushes the last value before release. A fitted tonal edit can reuse
a cached, scaled linear input to [render a smaller frame](../../src/develop/develop.c).
The reduced pass uses its own cache keys and still runs downstream edits.
Close inspection, geometry and detail controls retain normal resolution.
Individual scope previews are limited during the gesture. Repeated
exposes no longer cancel the same in-progress render. A rapid reversal on
a large viewer can reuse a preview for 150 ms before the full pass.
The final frame and exports use normal processing.

The Windows trace used four CPU threads, a generated 6000 x 4000 Bayer
DNG and three approximately three-second drags per control and size.
An 8 ms timer sent motion through GTK, reversing twice. Exposure traveled
from -1 to approximately +1.5 EV and Highlight from -48 to about +60.
Integer pointer positions on different track widths caused small endpoint
differences. The previous layout used the lower browser for comparison.
A local trace sampled the RGB surface passed to the presenter and counted
changed image hashes at GTK after-paint. It counted slider draws separately.
Gaps exclude the first update and the release. Settle time runs from
button-up to the paint of the final full-quality frame. These are
application timings. Physical display scanout and macOS are unmeasured.

Gaps and release times below are median / nearest-rank p95 / worst,
in milliseconds. For three releases p95 equals the maximum. At 2x the
old build had no two distinct updates in a single drag. Only one drag
produced a first frame. The HDR comparison includes the mapping change.

| Fitted image | Build | Rail paints | Image changes | Changes/s | First, median | Gap | Release |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1x Exposure | Previous | 516 | 85 | 9.4 | 198.3 | 97.2/140.0/236.9 | 195.3/199.2/199.2 |
| 1x Exposure | Revised | 542 | 291 | 32.3 | 52.9 | 32.7/50.9/77.1 | 137.5/140.1/140.1 |
| 1x Highlight | Previous | 519 | 72 | 8.0 | 189.5 | 98.8/186.8/780.1 | 106.2/127.6/127.6 |
| 1x Highlight | Revised | 542 | 470 | 52.1 | 69.3 | 17.0/34.5/68.9 | 64.5/76.5/76.5 |
| 2x Exposure | Previous | 183 | 1 | 0.1 | 2873.6 | n/a | 614.8/754.3/754.3 |
| 2x Exposure | Revised | 272 | 236 | 26.1 | 102.4 | 32.7/65.5/89.5 | 576.0/579.1/579.1 |
| 2x Highlight | Previous | 182 | 0 | 0.0 | n/a | n/a | 639.8/798.4/798.4 |
| 2x Highlight | Revised | 302 | 285 | 31.5 | 86.5 | 27.0/44.5/96.4 | 395.8/397.0/397.0 |

For each changed frame the trace also matched the worker's captured
history revision to an edit and took the last dispatched motion at or
before that edit. This estimates motion-to-image latency for displayed
revisions. Coalesced inputs have no separate paint. It excludes physical
device latency and scanout.

| Motion to paint, median / p95 / worst (ms) | Exposure | Highlight |
| --- | ---: | ---: |
| Previous 1x | 127.4/148.9/182.0 | 127.9/146.2/150.6 |
| Revised 1x | 48.0/73.7/98.6 | 32.7/40.0/74.8 |
| Previous 2x | 228.6 (one frame) | no frame |
| Revised 2x | 64.9/84.0/102.9 | 27.0/44.4/96.3 |

A prior pass on the same fitted view, before adjusting the browser height
on short windows, gave 32.1 and 51.9 changes/s at 1x and 26.9 and 30.2
at 2x. All 57 editor exports matched those from that pass pixel for pixel.

All twelve revised drags ended on full frames that matched the
corresponding redo hashes. No revision went backward. Six older frames
already queued at release painted within 33 ms. None of those frames was
published after release. In the previous build eight stale frames were
published after release. The longest delay until an older frame painted
was 430 ms. A separate stationary-release case checked that the image
returned to full quality with no additional motion.

At 2x the original full pipe received 52 data-stop interruptions during
input while the scope preview finished 61 passes. The revised trace
showed zero data stops in those drags. At 1x the median time since the
latest change when an image job was requested fell from 13.7 to 0.3 ms.
In the two original traces, p95 tag-check cost was at most 0.041 ms,
p95 time holding the history mutex was under 0.9 ms and three timed
autosaves each took under 0.55 ms. These operations did not account
for the long gaps here. Larger libraries could behave differently.

A separate 12 MP run gave 34.1 and 51.8 changes/s for Exposure and
Highlight. On the 24 MP input, simulated smooth scrolling gave 24.7 and
57.3 changes/s. One earlier Highlight frame completed after the last
scroll event and painted 15 ms later. A filled adjustment layer gave
37.6 and 52.2 changes/s. After eight short breaks in the 2x drags the
first changed paint took 34 to 59 ms from resumed input.

With OpenCL available on an RTX 3090, a simple stack gave 33.1 and 51.1
changes/s at 1x. An earlier trace combining Detail, Color Editor, a layer,
Levels and Curve showed repeated transfers between the GPU and CPU.
Median uploads to individual stages were 1.6 to 1.8 ms. A small mixed
[preview](../../src/develop/pixelpipe_hb.c) can now stay on the host.
The mixed test gave 28.3 and 50.9 changes/s. Detail alone took 9.5 ms
median per Exposure preview. These runs include scheduling and caching
differences and do not establish a universal device preference.

An additional 2x run with four threads and OpenCL enabled gave 24.9
and 32.5 changes/s. The Exposure release used CPU stages and reached
full quality after 603 ms. The Highlight release ran the HDR and tone
mapping kernels on GPU and took 271 ms. The scope preview was idle when
both release passes started. This does not explain the device choice.
Both release frames matched redo.

At 100% zoom, the editor kept the visible crop at full resolution
throughout each drag. With four CPU threads this gave 9.6 and 17.3
changes/s. With 32 threads and OpenCL enabled the rates were 26.2 and
37.5. Both settings changed, so these numbers describe the two runs
and do not isolate the effect of OpenCL.

One additional fitted Highlight drag used CPU processing on release and
OpenCL on redo. The final display hashes differed. Capturing both exact
hashes again showed a one-level difference in a single RGB8 channel on
41 of 1,059,240 pixels. This is consistent with rounding across devices.
The two CPU and four OpenCL-enabled follow-up drags each matched their
own redo frames exactly. All synthetic input hashes still matched.

Keep the current frontend for this pass. Removing repeated work and
separating fitted previews from full frames improved feedback without
replacing the engine. The remaining final-render cost and physical
display latency are separate questions. Measure the macOS presenter,
including drawable acquisition and scheduling, before attributing
stalls to it. If input or presentation is still limiting there, isolate
the edit commands and frame delivery interface before changing frontends.

### Restoring saved settings after 873838be

The [module GUI update](../../src/develop/imageop.c) now refreshes
field-bound controls even when the module has no private GUI data.
During history replay, each render uses the blend settings for its own
step. Replaying an earlier opacity no longer overwrites the live edit.
The render still registers dependencies for raster masks. The
[mask menu](../../src/develop/blend_gui.c) reads the current edit's
sources and names, so replay cannot replace a name during enumeration.
The saved history and mask formats are unchanged.

On Windows, the gesture driver checked 14 layer settings and eight
sharpening and noise reduction settings before editing a reopened
synthetic DNG and again after navigating away and back. The first wheel
step moved Exposure from +1.00 to +1.10 EV, Saturation from -100 to -99,
Opacity from 50% to 51% and sharpening Amount from 145 to 146. Each step
changed the exported pixels. Reopening and undoing each step reproduced
the saved RGB8 pixels exactly. The original and imported DNG retained
the same SHA-256 digest.

An additional regression test replayed a different mask mode. It changed
the editor's list of available masks before the fix. After the fix only
the render received the historical mode. The 512 x 384 TIFF image and
named mask pages matched the decoded 873838be exports. No changed pixel
from the Exposure, Saturation or Opacity steps fell outside the exported
mask. Sharpening applied to the whole image. The screenshot checks wait
for the selected image in both render paths and for the loading overlay
to clear. The initial control checks run before that wait.

The same checks passed on a disposable catalog saved by 873838be with
50% opacity. In a separate run, that build recorded 100% despite a 50%
edit. Both the catalog and exported XMP contained 100%. The corrected
build rendered both saved states identically to 873838be. It cannot
recover a value that never reached history.

### Test conditions and limits

On the earlier Windows builds, each workflow test logged 363 passing
checks, including intentional blocked-output and partial export cases.
The eight frame, display, curve and presenter test binaries ran 53 tests.
A fresh profile with a newly linked executable took 89.8 seconds to log
a mapped editor while another test was loading. The same executable took
4.7 and 8.6 seconds with two other fresh profiles on the same generated
PNG. These startup measurements are separate from the drag tests. The
cause of their variability remains unknown.

In a separate stress test, immediately choosing the remaining layer after
undoing a second layer exposed a stale row in 13 of 16 trials. Updating
the controls before the next input event cleared all 48 repeat trials.
Ten exports taken between undo and reselection matched the masked result
exactly. These are isolated tests with generated data. They do not measure
physical trackpad feel, camera-specific rendering or real-world noise.

The usual upstream photographic integration fixtures were not present.
No outside image library was used. The editor and workflow targets built
with and without OpenCL and AI. The full Windows test build encountered
an incompatible entry point in the upstream presets menu test. Earlier
standalone Windows unit tests needed test-only copies with ordinary C
entry points and two renamed helpers that collide with the Windows runtime. The optional Spektra pack
test was skipped. On the test display, GTK reported monitor warnings.
On the first launch after relinking, one Windows trace spent about 58 s
loading plugins. The same binaries with another fresh profile spent about
1.1 s in that phase. The reason for the difference is unverified.

The [packaged smoke test](../../src/tests/develop_smoke.py) replays
one saved edit per new operation against a generated DNG, checks
protected destinations, and verifies the mapped Studio controls on the
two startup paths. It does not automate physical gestures on macOS.

## Desktop references

Public Capture One desktop help, consulted December 2026. These describe
interaction targets on Windows and macOS. Tool availability, key bindings
and presentation vary by version and workspace.

- [Slider controls](https://support.captureone.com/hc/en-us/articles/360002484318-Adjustments-controls-Sliders),
  [wheel preference since Capture One 20](https://support.captureone.com/hc/en-us/articles/360004339077-Using-the-mouse-scroll-to-change-a-slider-s-value)
  and [tonal regions](https://support.captureone.com/hc/en-us/articles/360002602737-Recovering-details-in-the-highlights-and-shadows).
  The exact step multipliers, drag modifiers and timeouts above are Develop choices.
- [Dehaze and sampled shadow tone](https://support.captureone.com/hc/en-us/articles/360015551837-The-Dehaze-tool-overview).
  Develop uses the sampled color for the airlight estimate and retains native distance control.
- [Advanced Color Editor, 16.9](https://support.captureone.com/hc/en-us/articles/39995923218845-Color-Editor-Advanced)
  and [sampled range selection](https://support.captureone.com/hc/en-us/articles/360002601738-Adjusting-a-color-range).
  The wheel, selection math and eight-range limit are specific to Develop.
- [Layer types](https://support.captureone.com/hc/en-us/articles/360002622378-Selecting-Layer-types),
  [opacity](https://support.captureone.com/hc/en-us/articles/360002615497-Opacity-slider-effect-in-the-Layers-tool)
  and [mask editing](https://support.captureone.com/hc/en-us/articles/360002601658-Overview-of-Layers-and-Masks).
- [Output levels](https://support.captureone.com/hc/en-us/articles/360002603497-Adjusting-output-levels)
  and [Luma curve](https://support.captureone.com/hc/en-us/articles/360002604017-Improving-contrast-without-altering-saturation-in-the-Curve-tool).
- [Perspective guides and amount](https://support.captureone.com/hc/en-us/articles/360002588058-Keystone-correction),
  [lens profiles](https://support.captureone.com/hc/en-us/articles/360002582318-The-Lens-Correction-tool),
  [sharpening](https://support.captureone.com/hc/en-us/articles/360002606917-Adjusting-sharpening-in-the-Sharpening-tool)
  and [noise reduction](https://support.captureone.com/hc/en-us/articles/360002615758-The-Noise-Reduction-tool).
