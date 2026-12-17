# Develop Studio 1.2 editing guide

December 2026. This revision follows Studio 1.1 at local `4f876563` and
private source `9bfa6edf`. The [workspace](Studio.md) and [source history](Source.md)
describe the starting point. Use disposable copies and an isolated profile
when testing. See [compatibility](#compatibility) before opening old edits.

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
step back in. Individual image HDR rows map -100 to +100 linearly onto -2
to +2 EV of the -2, -4, -1 and -5 EV bands of `toneequal`, in Highlight,
Shadow, White, Black order. These bands overlap. Positive values raise
the corresponding band. Zero leaves its gain alone. A layer has its own
tone response described below.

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
**Refine** opens the native mask controls. Drawings, gradients and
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
Automatic subject/background segmentation and cross-image mask
retargeting remain outside this revision.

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
- **Refine** exposes [manual detail processing](../../src/iop/developdetail.c).
  Single Pixel limits isolated outliers. Luminance and Color threshold
  independent components of a wavelet decomposition. Details restores
  luminance texture. Sharpening works on log luminance with radius in
  pixels, threshold in stops and Amount in percent. Halo suppression
  limits overshoot relative to local extremes. Judge detail at 100%.
  Profiled denoise, unsharp mask, defringe, hot pixels and film grain
  remain separate operations.

These are independent implementations. There is no measured rendering
match to another editor, camera-specific noise calibration for the manual
controls or claim about identical lens profiles. The crop remains bounded
by the processed image. AI reference cropping, a dedicated perspective
loupe, diffraction and moire controls, and neural denoise are outside this
pass. The existing crop guides and advanced tools remain available.

## Compatibility

The [order tables](../../src/common/iop_order.c) add five disabled-by-default
CPU operations without reordering previous operations. `developdetail`
precedes color calibration. `developcolor` follows the color equalizer.
`developlayer` precedes the RGB saturation curve. `developlevels` and
`developcurve` follow tone mapping. Their version 1 parameters, layer
instances and masks travel in native history and export. OpenCL can
still run surrounding stages. Mixed pipelines incur transfers.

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
| GPU interoperability | CPU and mixed OpenCL output differed by at most one level per RGB8 channel for a synthetic DNG, a masked layer and a combined edit. The new operations ran on CPU in both cases. |

In a separate stress test, immediately choosing the remaining layer after
undoing a second layer exposed a stale row in 13 of 16 trials. Updating
the controls before the next input event cleared all 48 repeat trials.
Ten exports taken between undo and reselection matched the masked result
exactly. These are isolated tests with generated data. They do not measure
physical trackpad feel, camera-specific rendering or real-world noise.

The usual upstream photographic integration fixtures were not present.
No outside image library was used. The standalone Windows unit tests
needed test-only copies with ordinary C entry points and two renamed
helpers that collide with the Windows runtime. The optional Spektra pack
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
