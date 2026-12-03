# dsp/

GPU-accelerated spectrum + waterfall rendering via Qt RHI, through `QRhiWidget`.

Graphics API: `QRhiWidget` defaults to Metal on macOS, Direct3D 11 on Windows and OpenGL elsewhere
(Qt docs, `QRhiWidget::setApi()`). Both widgets also call `setApi(Metal)` on macOS. Nothing selects
Vulkan, so Linux, the Raspberry Pi and the Flatpak render with OpenGL. When no `QRhi` can be
created, `QRhiWidget::renderFailed` fires; `SpectrumController` logs it.

Qt version: `QRhiWidget` needs Qt 6.7 or later. The QRhi classes (`QRhi`, `QShader`,
`QShaderDescription`) have no source or binary compatibility guarantee across Qt minor releases
(Qt docs, QRhiWidget). They are included as `<rhi/qrhi.h>` through `Qt6::GuiPrivate`. Re-test the
panadapter on every Qt minor bump; every release package is built with the one Qt named in
`.github/qt-version` (Flatpak takes the same minor from the KDE runtime).

QRhi changes: `QRhiWidget` may call `initialize()` again with a different `QRhi` (a GPU switch, a
device loss such as a Windows TDR or an unplugged eGPU, a grab before the widget is shown, a move
to another top-level window), and calls `releaseResources()` before the old one is destroyed. Both
widgets keep every QRhi object in one `m_gpu` struct: `releaseResources()` drops it whole, and
`initialize()` compares `rhi()` with the QRhi it last used, drops everything on a change and
recreates what is missing, re-uploading the colour LUTs and starting the waterfall empty. Add a new
GPU resource to `m_gpu` and nowhere else. `test_rhiwidgetlifecycle` drives that path with its own
Null-backend QRhis (the offscreen platform cannot create one for a `QRhiWidget`); the pipelines
built in `render()` are not covered there.

## Files

- `panadapter_rhi.{cpp,h}` — Main panadapter (spectrum + waterfall). Click-tune, passband overlays, DX spot overlays, TX markers. Naturally large (RHI pipeline + buffer management).
- `minipan_rhi.{cpp,h}` — `MiniPanRhiWidget`, the per-VFO mini-pan. Its frequency axis is each MiniPAN frame's own centre and span (3 kHz in CW, 12 kHz in DATA-A, chosen by the radio; `docs/k4-protocol-quirks.md` section 15), and its passband, marker, notch and RTTY space line are placed on that axis by the panadapter's rules in `SpectrumGeometry`, from the dial the controller reports.
- `panadapter_constants.h` — Shared rendering parameters: RTTY shift, grid cell size, line widths, dash pattern. Texture and history dimensions are **not** here; they live in `panadapter_rhi.h` (`BASE_TEXTURE_WIDTH`, `MAX_WATERFALL_HISTORY`).
- `waterfallgeometry.{cpp,h}` — `WaterfallGeometry::` namespace. Which stored waterfall row each screen pixel shows (visible-row count, rows drawn one per **panel** pixel using PanelScale's real-valued framebuffer-to-panel ratio — so macOS's fractional "scaled" modes get one row per panel pixel instead of one per framebuffer pixel, which the display pipeline used to merge — with row edges shifted onto the panel's grid wherever the widget sits for the whole-factor case, ring offsets, the uniforms `waterfall.vert` consumes), and which palette colour a level gets (the colour window from REF, SCALE and `#WBS`, the byte a row captures, the shader's `colorLow`/`colorGain`). Also SPEED (`SpeedLevels`, `speedPlanFor`), a QK4 setting that never changes `#FPS`: the operator picks a level **1 (slowest) to 5 (fastest)** and that bare number is all the key shows. The ladder is an exact doubling - 1/2, 1, 2, 4, 8 ring rows written per frame - and every level is measured in **panel** pixels, so one press is worth the same factor on every display. Level 2 is Fill, one row per panel pixel. Level 1 folds two frames into a row by each bin's peak (`foldPeak`); levels 3-5 write the same frame into 2, 4 or 8 consecutive rows. A fractional rate (which an interface scale can still produce) is spent by writing an extra row every few frames - `nextRowAdvance` carries the remainder in `heldRows` and `scrollPhaseFor` holds it back - never by drawing a taller row: a drawn height re-scales every row already stored the moment the level changes, which is the stretch-then-compress the fast steps showed on the bench (2026-12-03). `physicalRowHeightFor` keeps its density arguments only to pin that: it must return the same number whatever they are. The number is a fixed index, never renumbered: a level the window is too short to hold `MIN_VISIBLE_ROWS` moments at is withdrawn (`speedLevelFits`/`stepSpeedLevel`), which is why the fastest levels appear only on a tall waterfall. Seconds of history are **deliberately not shown** on the key - they move with the window height, the `#WFH` split and the measured frame rate; `secondsOnScreen` serves the `qk4.spectrum.diag` line. `scrollPhaseFor` is the sub-row scroll residual that closes a row advance to zero over the measured row interval: the ring jumps whole rows when frames arrive, and this spreads the travel across the display refreshes in between, which is what stops the fast steps lurching. A row advance therefore need not be a whole number of frames, because `waterfall.frag` reconstructs rows with a cubic B-spline at a continuous phase instead of snapping each to a texel centre, with `tapSlackRows` telling it how far below the oldest visible row the taps may reach. Mirrors the shaders' math so both can be tested without a GPU; covered by `test_waterfallgeometry`.
- `poweraverager.{cpp,h}` — `PowerAverager`: the radio's `#AVG n` as the mean power of each bin over the last n frames, in dB. Power, because averaging dB values pulled the noise ~2.5 dB low and flat; the last n frames, because a running power blend left a strong signal fading for over a second after it stopped. The K4 does not average the stream, so both pans run this client-side. Covered by `test_poweraverager`.
- `spectrumgeometry.{cpp,h}` — `SpectrumGeometry::` namespace. The frequency axis: operating mode and DATA sub-mode as enums (parsed once in the setters, not compared as strings per frame), the CW display centre shared by the panadapter, its frequency-scale and band-plan overlays and click-tune, passband edges and marker position for primary and secondary VFO, frequency ↔ horizontal position on a display of a given centre and span (both widgets), the manual notch's frequency, the default CW pitch, and the bounds check on a PAN frame's wire-supplied bin count. Pure arithmetic on Qt Core, covered by `test_spectrumgeometry`.
- `spectrumscale.{cpp,h}` — `SpectrumScale::` namespace. The amplitude axis: dBm → chart fraction, S-unit dBm values, and which values earn a label at a given size. Pure arithmetic, no widget dependency, covered by `test_spectrumscale`.
- `bandplanstrip.{cpp,h}` — `BandPlanStrip::` namespace. Layout of the band-plan strip at the top of the panadapter: mode-segment blocks, out-of-band blocks past the band edge (so the strip always spans the full width), the pinned band tag, sticky mode labels and marker labels that never overlap. Pure arithmetic; `BandPlanOverlay` in `panadapter_rhi.cpp` only paints it. Covered by `test_bandplanstrip`, including a sweep of every region × band × span.
- `dashgeometry.h` — `DashGeometry::` namespace. Builds the vertices for a dashed vertical overlay line and caps itself at the buffer size `PanadapterConstants::MaxDashFloats` states. Depends on Qt Core only — kept out of `rhi_utils.h` so `test_panadapterdashes` needs no private Qt headers.
- `audioupsampler.{cpp,h}` — `AudioUpsampler`, a streaming windowed-sinc 4:1 interpolator (12 kHz → 48 kHz) for the TCI receive path. Not used by the renderer; lives here as signal processing. Stopband rejection pinned by `test_audioupsampler`.
- `rhi_utils.h` — Shared RHI helpers: shader loading, the uniform-block structs shared with the shaders, overlay staging.
- `waterfallcolorlut.h` — The waterfall's 256-entry colour table (`RhiUtils::generateWaterfallColorLUT`). Qt Core only, so `test_waterfallgeometry` can check colours against the real table.
- `shaders/` — Vulkan-style GLSL (`#version 440`), compiled at build time to `.qsb` by `qt6_add_shaders()` in `CMakeLists.txt` and loaded from `:/shaders/src/dsp/shaders/*.qsb`.
  - `spectrum_fill.{vert,frag}` — the panadapter's filled spectrum trace. Opaque (0.9) all the way down: the band noise is drawn at the bottom, so nothing fades there. `SpectrumGeometry::fillAlphaFor` mirrors its alpha for `test_spectrumgeometry`.
  - `spectrum.{vert,frag}` — the mini-pan's spectrum trace.
  - `waterfall.{vert,frag}` — the waterfall, in both widgets.
  - `overlay.{vert,frag}` — flat-colour overlay geometry (passband, markers, grid lines), in both widgets.

## Amplitude axis

The radio owns it: `#REF` is the bottom of the window in dBm, `#SCL` its height in dB, so the
visible range is `[REF, REF + SCALE]` and a bin's height is `(dBm - REF) / SCALE`. Bin dBm is
`raw_byte - RhiUtils::K4_DBM_OFFSET`.

Nothing is subtracted from that. The renderer used to remove a smoothed per-frame minimum — an
automatic noise-floor tracker — which moved the trace by roughly 20% of the chart height depending
on band conditions, so signal height tracked the noise rather than the signal, and no dBm or S-unit
label could be correct. Auto-reference is the radio's job: in `AR=Auto` the K4 adjusts REF itself
and reports it, which arrives as `#REF` like any other change.

**Do not reintroduce a display-side baseline.** The trace and the scale labels both route through
`SpectrumScale::normalizedForDb` specifically so they cannot disagree about where a given dBm
belongs.

## Waterfall brightness

The waterfall is not drawn on the REF..REF+SCALE window. Levels are placed in the palette by a
colour window, `WaterfallGeometry::colorWindowFor(REF, SCALE, #WBS)`: the window spans SCALE dB, with
its bottom at `REF - SCALE × #WBS / ColorRangeDivisor` (40). It was fitted to photos of a K4D
(2026-10-30, WWV, AutoRef, `#WBS` 14, SCALE 25/50/80) and is pinned by tests in that one function so
it can be corrected from K4 screenshots without touching anything else. What it rests on: the K4
manual says a higher WTR CLRS (`#WBS`, 5-30) "will use brighter colors for a given amount of
waterfall signal intensity", the K4's waterfall is brighter at a smaller SCALE, and AutoRef parks REF
on the average noise. Noise a few dB above REF lands at about 0.4 of the palette (mid blue, dark
troughs, light-blue peaks), as on the K4's own screen; the old REF..REF+SCALE mapping put it at about
0.05, which the palette draws black. The `#WBS` term (every photo was at 14) and the default of 14 dB
before the radio reports `#WBS` are unverified. The palette itself (`waterfallcolorlut.h`) is
unchanged.

Rows store the palette position under the window in effect when they were captured
(`WaterfallGeometry::capturedByteFor`, 0 reserved for "no data") and `waterfall.frag` passes them
through (`colorLow` 0, `colorGain` 1), so an AutoRef step or a `#WBS` change recolours only new rows. The mini-pan does the
same with its receiver's REF and the shared `#WBS`.

S-units follow the amateur convention — S9 = -73 dBm, 6 dB per unit, round decades above S9 — and
are drawn at their true dBm positions rather than at even divisions of the widget. Labels outside
the window are omitted, never clamped; clamping is what once printed S1 at two different heights.

Label density follows the space available: neighbouring labels stay at least
`SpectrumScale::kLabelPitchLines` (2.5) lines of the label font apart, measured with
`QFontMetricsF::lineSpacing()` against the spectrum area's height after the waterfall split. SCALE,
REF, the waterfall share, the window size and the font size all change the step (5, 10, 20 … dB)
with no extra wiring. The tick sits after each label, and DX spot labels keep out of the column
(`PanadapterRhiWidget::amplitudeAxisWidthPx()`, measured from the label font).

## Mini-pan amplitude

The mini-pan uses the panadapter's rules with its own byte zero: MiniPAN bins are 1 dB per byte,
`dBm = byte - SpectrumScale::K4_MINIPAN_DBM_OFFSET` (118), measured against `SMH` on the WWV carrier
(the pairs and their 13 dB scatter are in `spectrumscale.h` and pinned by `test_spectrumscale`).
Byte 0 (-118 dBm) is the floor; much of the noise arrives as 0.

Its window is its receiver's `[REF, REF + SCALE]` — `#REF` for Main, `#REF$` for Sub, the shared
`#SCL` — through `SpectrumScale::normalizedForDb`, and its waterfall colours come from
`WaterfallGeometry::colorWindowFor` with the same REF and `#WBS`. The K4 has no mini-pan REF or SCALE
of its own (the Programmer's Reference lists only `#MP` / `#MP$`), so it borrows the receiver's.

**REF is corrected for the bin width first** (`SpectrumScale::refOffsetForBinWidth`, 2026-11-26). A
bin's level is power in that bin, so it scales with the bin's width, and REF only means anything at
the resolution bandwidth it was derived for — AutoRef places the *main* pan's noise at REF. The
mini-pan is 1024 bins over 3 or 12 kHz where the main pan is 1024 over a tier up to 384 kHz, so its
bins can be thirty-two times narrower and its noise correspondingly lower. `SpectrumController`
passes the main tier's Hz per bin down on every PAN frame and the mini-pan adds
`10*log10(ownHzPerBin / mainHzPerBin)` to REF; the offset is 0 until both widths are known, which is
exactly the old behaviour. Uncorrected, on 40 m against a 384 kHz tier the gap was 15 dB: the
mini-pan's noise median (-113 dBm) sat half a dB *below* the bottom of a window built from REF -101,
so the whole floor drew black at palette 0.000 while an S9+ voice peak reached only 0.68 (bench, K4D
SN1641, 2026-11-26). Corrected, the noise sits at 0.28 and the peak at 0.97.
`test_spectrumscale::miniPanNoiseLandsWhereTheMainPansDoesOnceRefIsCorrected` pins that geometry end
to end.

The byte-0 clipping above is not recoverable — a quarter to a third of the bins arrive there — so
the bottom of the mini-pan's noise reads flatter than the panadapter's, and the clipped tail biases
its median about 3 dB high against the main pan's noise. `qk4.spectrum.diag` prints a `MINIPAN` line
once a second with the byte distribution, both bin widths, the offset and the palette positions
reached; that line is how all of the above was measured.

As on the panadapter, nothing is subtracted: the old mini-pan read
`byte / 10` over a fixed window and removed a smoothed per-frame minimum, the tracker this README
forbids. Smoothing is a `PowerAverager`, like the panadapter's.

`K4_DBM_OFFSET` (162, in `spectrumscale.h`) was measured against the radio's own dBm meter (`SMH`)
on a steady carrier, at two span tiers; the comment there has the numbers. The bins are power per
bin, so noise rises 3 dB each time the span tier doubles while a carrier stays put.

With `qk4.spectrum.diag` enabled a `CALIB` line compares the radio's reported noise floor against
the 5th-percentile bin. That is a sanity check, not the calibration: noise statistics put the
percentile some dB below the floor (median about 3-4 dB above it) even with the offset right. Recalibrate
from a carrier against `SMH`, not from this line.

## Sampling

The spectrum trace and the waterfall read the same full-tier bins (the trace averaged and eased,
the waterfall averaged) through a `Linear` sampler, with one horizontal mapping:

- `spectrum_fill.frag` and `waterfall.frag` → `tierU = (1 - spanRatio) / 2 + u * spanRatio`, then
  `texU = (binOffset + clamp(tierU * binCount, 0.5, binCount - 0.5)) / textureWidth`. The visible
  span is centred in the tier, bin i's centre is at i + 0.5, bilinear blends the two nearest bins,
  and the edges clamp to the outer bin centres so they never blend with the empty texels. Until
  2026-10-30 the trace cropped whole bins in C++ and drew bin i at the left edge of its slot, half
  a bin or more left of the waterfall (SPEC-011), and the waterfall was nearest-neighbour (`8ad70ea`,
  hard bin edges), which at narrow spans drew each bin as a ~6 px block while the K4 front panel
  looks smooth even at #AVG 1. The `floor()` on `binOffset` stays: it matches the C++ integer
  division that centres the bins and fixed a blur at 5/8/11 kHz spans.
- `waterfall.frag` → `texV = (floor(texV * storedRows) + 0.5) / storedRows`. Time is snapped, not
  blended: a V between two rows makes bilinear blend **two different moments in time**, which is
  the vertical smear; snapping is also what makes any rows-per-pixel ratio unblended rather than
  only 1:1. `storedRows` of 0 opts out — the mini-pan passes that, because it spreads a fixed
  100-row buffer over its own height and may be downsampling, where the blend is a useful box
  filter. The visible-row fraction must stay `visibleRows / storedRows`; a `- 1` there (which the
  panadapter carried) resolves the top pixel to `writeRow - 2` once snapped, hiding the newest row.

There is no Lanczos. A 6-tap Lanczos-3 kernel existed briefly (`050eb4f`) and was replaced by
hardware bilinear in `f274687` — equivalent quality on a wide texture, less shader complexity.

Neither axis stores anything downsampled: rows are one K4 frame each and hold all 1024 tier bins, so
resampling on resize cannot recover detail that is not there. The mini-pan averages its 1024 bins
into a 512-wide texture (`minipan_rhi.cpp`); that loses nothing, because every MiniPAN frame captured
(1192 of them, 2026-10-30) carries 512 values each sent twice.

## Ownership

Owned by `SpectrumController` (`controllers/spectrumcontroller.cpp`).

## Data flow

K4 spectrum packets → `Protocol` (I/O thread) → `ConnectionController` (re-emits, queued to the main thread) → `SpectrumController` → `PanadapterRhiWidget` / `MiniPanRhiWidget`.

Spectrum display state includes #AR (auto-reference), #SCL (scale), #SPN (span), #REF (reference level), #WFC (waterfall color), #WBS (waterfall colour range), #WFH (waterfall height) — all stored on `SpectrumDisplayState` in `models/radiostate/`.

## See also

- `docs/k4-protocol-quirks.md` → "PAN spectrum tiers" — tier boundaries, sample rates, bin counts,
  and why the waterfall is cleared when the radio changes tier.
- `docs/k4-protocol-quirks.md` → "Span dial skips 6 kHz going up".
- `controllers/spectrumcontroller.cpp` — all wiring + click-tune logic.
