#ifndef DSP_WATERFALLGEOMETRY_H
#define DSP_WATERFALLGEOMETRY_H

#include <QtGlobal>

#include <array>

// Which stored waterfall row each screen pixel shows. Pure arithmetic with no Qt widget or RHI
// dependency so it can be tested directly — the shaders cannot be unit tested at all, and the bug
// that prompted this was arithmetic: the visible-row fraction carried a -1 that, once V snapping
// landed, would have dropped the newest complete row off the top of the display.
//
// The waterfall texture is a ring of `storedRows` rows. `writeRow` is the row about to be written,
// so it holds stale data and must never be sampled; the newest complete row is `writeRow - 1`. The
// display shows the newest `visibleRows` of them, oldest at the bottom.
namespace WaterfallGeometry {

// Device pixels each row is drawn with: one row per PHYSICAL pixel of the panel.
//
// Normally a device pixel is a physical one and this is 1. When the OS draws a framebuffer larger
// than the panel and scales it down (macOS "HiDPI" on a 4K panel: 7680x4320 halved to 3840x2160,
// still devicePixelRatio 2), a 1-device-pixel row is half a physical pixel, and every one-row
// scroll step moves the image by half a physical pixel. The display's downscale then pairs the rows
// differently on alternate steps: a one-row feature is crisp in one physical pixel, then smeared at
// half strength across two, then crisp again — the whole noise field twinkles at half the frame
// rate while it scrolls. With rows as tall as the downscale factor, each step is exactly one
// physical pixel and the scroll is rigid again.
//
// Only a whole factor can be honoured (2.0 within 1%); a fractional macOS "scaled" mode has no row
// height that lands on the panel's grid, so it keeps 1. Below 1.5 is 1.
int devicePxPerRowFor(qreal framebufferPixelsPerPanelPixel);

// Rows added to V (waterfall.vert's rowShift uniform) so that each devicePxPerRow-tall row covers
// exactly the device pixels of one physical pixel, not half of one and half of the next.
//
// Rows are counted up from the waterfall's bottom edge, but the panel's pixels are counted down
// from the top of the framebuffer: physical pixel n is framebuffer rows n*k .. n*k+k-1. Whether the
// two grids agree depends on where the widget sits. At DPR 3 (macOS 2x times a 1.5 interface
// scale) a widget whose bottom edge is at logical y 377 ends at framebuffer row 1131 — odd — so
// unshifted 2-pixel rows straddle physical pixels and the twinkle is back.
//
// viewportBottomFramebufferRow is the framebuffer row just below the waterfall (its bottom edge,
// counted from the top of the window). Returns -(that row mod k) / k: 0 when the grids agree, else a
// shift that starts the bottom row early, leaving a partial row of the next-older history under it.
// That extra row means one more stored row is on screen; visibleRowsFor's clamp does not know, so
// the caller must keep visibleRows <= storedRows - 2 whenever this is non-zero.
float rowShiftFor(qint64 viewportBottomFramebufferRow, int devicePxPerRow);

// Rows to draw for a waterfall this tall: one row per PHYSICAL pixel of the panel, clamped to what
// is stored less the row reserved for the write head. A result below the height over the ratio means
// the clamp bit and the rows are stretched.
//
// framebufferPixelsPerPanelPixel is PanelScale's real-valued ratio, not a whole number. WHY it need
// not be whole any more: the shader reconstructs rows with a cubic kernel at a continuous phase, so
// a row 1.566 framebuffer pixels tall is drawn as 1.566. Before that, only a whole factor could be
// honoured and macOS's fractional "scaled" modes fell through to one row per FRAMEBUFFER pixel - on
// a 4K panel driven at 3008x1692 that is 0.64 of a panel pixel per row, so the display pipeline
// merged about three rows into every two panel pixels and the detail went with it (Mike's test
// configuration, 2026-11-26).
int visibleRowsFor(float waterfallHeightPx, int storedRows, int minRows, qreal framebufferPixelsPerPanelPixel = 1.0);

// ---- Speed: how a stored row maps onto the screen ---------------------------------------------
//
// SPEED is a QK4 display setting (the K4 has no such command). It never changes how often the radio
// sends spectrum frames (#FPS): it changes how much screen each frame takes.
//
// The operator sees a plain number, 1 (slowest, most history) to 10 (fastest). WHY a bare ordinal
// and not seconds: the seconds a level comes to depend on the window height, the #WFH split and the
// radio's measured frame rate, so a seconds-valued key moved on its own as any of the three drifted,
// and a level sitting near a rounding boundary flickered between two numbers with nothing touched
// (SPEED 1/3 over 693 rows at 14.9 Hz computes 15.50 s exactly). Those are QK4's internals; the
// operator picks a speed and watches the screen. Seconds remain in the qk4.spectrum.diag line, for
// whoever is debugging it.
//
// The number is a fixed index into this table, not a position in whatever happens to fit. A level
// the current window is too short for is SKIPPED when stepping, never renumbered, so level 7 is the
// same speed whatever size the window is.
enum class RowUnit {
    // One row per PHYSICAL pixel of the panel: the sharpest picture and the longest history the
    // display can hold. A 4K panel is meant to get more of both than a 1080p one.
    PanelPixel,
    // A vertical magnification, counted in LOGICAL pixels so the picture travels at the same visible
    // speed on every display. Counting it in framebuffer pixels made the same level scroll at half
    // the speed and hold twice the history on a 2x panel (bench, 2026-11-26).
    LogicalPixel,
};

struct SpeedLevel {
    int framesPerRow = 1; // above 1, that many frames peak-folded into each row
    RowUnit unit = RowUnit::PanelPixel;
    float rowHeight = 1.0f; // in `unit`s
};

// Slowest first, each level exactly twice the speed of the one below it.
//
// WHY the slow end is one 2x fold and not a 3x or 4x one. 4x was 2.7 minutes of history and 3x about
// two, and on the bench both read as too slow to be worth a rung (Mike, 2026-11-26 and 2026-12-03).
// A 2x fold is around a minute on a typical window, which is still a propagation view - several FT8
// cycles and the shape of an opening - and it leaves the whole ladder on a single factor.
//
// WHY the fast side is panel pixels and not logical ones (Mike, 2026-12-03, reversing 2026-11-26).
// Logical pixels kept a level's seconds constant across display densities, but it made the step from
// Fill worth dpr/panelRatio - 2.5x on a 1.25 interface scale, 2.0x on a plain Retina, and 1.0x on a
// 1x display, where the level collapsed into Fill and had to be withdrawn. So the one knob an
// operator presses changed by a different factor on every machine, and the ramp read as uneven. As
// multiples of Fill the steps are 2x everywhere, no level can collapse into Fill, and all five
// finally behave alike - Fill and the folds were always panel-based. What this gives up is that a
// denser panel now scrolls levels 4-5 slower in apparent terms and holds more history, exactly as it
// already did at Fill.
//
// It is only expressible at all because the fractional part of a rate is now spent by writing an
// extra row every few frames (nextRowAdvance). While it was spent by drawing a taller row, a rate
// had to be close to a whole number of pixels or the picture visibly re-scaled on every level change.
//
// WHY it stops at five (Mike, 2026-12-03). The ladder ran to ten, and the five above this covered
// 10 s down to under 2 s of history - faster than anything that can be read, and five more presses
// to get past. Five levels span roughly two minutes to ten seconds, which is the range an operator
// actually moves between. A saved level above five lands on Fill, the same as any other value this
// table does not define (clampSpeedLevel).
inline constexpr std::array<SpeedLevel, 5> SpeedLevels{{
    {2, RowUnit::PanelPixel, 1.0f}, // 1  slowest: two frames peak folded into each row
    {1, RowUnit::PanelPixel, 1.0f}, // 2  Fill
    {1, RowUnit::PanelPixel, 2.0f}, // 3
    {1, RowUnit::PanelPixel, 4.0f}, // 4
    {1, RowUnit::PanelPixel, 8.0f}, // 5  fastest
}};
inline constexpr int SpeedLevelMin = 1;
inline constexpr int SpeedLevelMax = static_cast<int>(SpeedLevels.size());
// Fill sits at 2, not in the middle: one fold below and three faster steps above. WHY (Mike,
// 2026-12-03): with two folds the slowest level was 108 s on his window and still too slow, and the
// fold side is quantised - only a whole number of frames integrates into a row - so a 3x fold then a
// 2x one forced a 1.5x first step where every other step was 2x. One fold removes both at once: the
// ladder becomes an exact doubling at every step, which is what a speed control should feel like.
inline constexpr int SpeedLevelFill = 2;
inline constexpr int MaxFramesPerRow = 64;
// The mirror of MaxFramesPerRow on the fast side: ring rows one frame may be duplicated into. The
// tallest level the table offers is 8 logical pixels, which is 24 physical rows at dpr 3, so this is
// headroom rather than a limit anyone reaches - it is here so a bad dpr cannot ask for a slack
// deeper than the ring.
inline constexpr int MaxRowsPerFrame = 64;
// Fewest rows any plan may draw: one row is a single colour band, not a waterfall. Duplication is
// held to it in FRAMES, so it never trades the whole history for a taller row.
inline constexpr int MinDrawableRows = 2;

// `level` held to the table, with anything unrecognised landing on Fill.
int clampSpeedLevel(int level);

// Physical pixel rows one drawn row covers at `level` on a display with this device pixel ratio and
// framebuffer-to-panel ratio.
//
// The answer need not be a whole number (dpr 1.5 at three logical pixels is 4.5). That is safe
// because the shader reconstructs rows with a cubic kernel at a continuous phase instead of snapping
// each row to a texel centre. The snap is what turned a fractional height into rows of 12 and 13
// pixels in a pattern that slid through the picture as it scrolled.
float physicalRowHeightFor(int level, qreal dpr, qreal framebufferPixelsPerPanelPixel);

// Seconds of history `level` puts on screen over `pixelRows` at `lineRateHz`. 0 when the rate is not
// known yet, which is the first second or so of a connection. DIAGNOSTIC ONLY - this number is not
// shown to the operator; see the note at the top of this section.
double secondsOnScreen(int pixelRows, int level, double lineRateHz, qreal dpr, qreal framebufferPerPanel);

struct SpeedPlan {
    int visibleRows = 0;            // rows drawn over the waterfall's height
    int framesPerRow = 1;           // spectrum frames folded into each stored row
    float pixelRowsPerRow = 1.0f;   // physical pixel rows each drawn row covers; fractional is fine
    int rowsPerFrame = 1;           // MOST ring rows one frame may write; 1 unless duplicating
    float rowsPerFrameExact = 1.0f; // rows per frame AVERAGED over frames; fractional is the point
};

// Distinct spectrum frames a plan puts on screen: what the operator reads as history, and the
// quantity a minimum row count is really about. Duplication writes the same frame into several rows,
// so visibleRows alone stops meaning "moments on screen" once rowsPerFrameExact is above 1.
int framesOnScreen(const SpeedPlan &plan);

// Rows of slack the shader must keep below the oldest visible row: the most rows one advance can
// write, the sub-row remainder a fractional rate leaves held back, and one row for the cubic
// kernel's reach.
int tapSlackRowsFor(float rowsPerFrameExact);

// How many ring rows this frame writes, when the rate is fractional.
//
// WHY a frame cannot simply be drawn 2.5 rows tall. A drawn height is applied when the ring is
// RENDERED, so changing it re-scales every row already stored - the stretch at 3->4 and the squeeze
// back at 5->6 that Mike photographed on 2026-12-03, where his Auto interface scale of 1.25 puts the
// fast ladder on 2.5, 3.75, 5, 7.5 ... physical pixels and floor() could only ever spend the whole
// part. Spending the fraction at WRITE time instead - 3 rows this frame, 2 the next, averaging 2.5 -
// keeps every stored row exactly one panel pixel, so nothing is ever re-scaled and the cubic
// reconstruction never blends two moments.
//
// `heldRows` carries the fraction between frames. The ring advances the CEILING of what is owed and
// the excess (always under one row) is handed to the scroll residual to hold back, which keeps V
// behind the write head - the direction the tap slack reserves - and makes the travel per frame
// exactly `rowsPerFrameExact` rather than wobbling between 2 and 3.
struct RowAdvance {
    int rows = 1;          // ring rows to write now
    float heldRows = 0.0f; // rows over-advanced, for the residual to hold back; [0, 1)
};
RowAdvance nextRowAdvance(float rowsPerFrameExact, float heldRows);

// pixelRows is visibleRowsFor's answer for this height (one row per panel pixel). Exact in the sense
// that matters: nothing here reads a measured frame rate, so the plan cannot hop between two answers
// as the rate drifts.
//
// Above Fill there are two ways to make a frame cover more screen, and `allowDuplication` picks
// between them. Both travel the SAME distance per frame - rowsPerFrame x pixelRowsPerRow is the row
// height either way - so the ladder's speeds and its seconds on screen are identical. What differs
// is WHEN the decision is applied:
//
//   duplication  writes the frame into `rowsPerFrame` ring rows, each one panel pixel tall. A
//                write-time choice, so changing level leaves every row already stored untouched -
//                the new speed feeds in from the newest edge, exactly as the folds (levels 1-3) do.
//                Rows stay panel-native, so the cubic reconstruction never blends two moments.
//   magnification draws one row `pixelRowsPerRow` pixels tall. A draw-time choice, so changing level
//                re-scales the whole ring in one frame - the lurch Mike reported on 2026-12-03 at
//                every step from 3 upward, and absent from 1-3 because those only change the fold.
//
// Duplication can only buy a WHOLE number of rows, so a fractional height (level 5 at dpr 1, 1.5 px)
// keeps its fraction as magnification: rowsPerFrame takes the integer part and the remainder is
// drawn. At dpr 2, where every fast level lands on a whole number of physical pixels, duplication
// covers the ladder outright.
SpeedPlan speedPlanFor(int pixelRows, int level, qreal dpr, qreal framebufferPerPanel, bool allowDuplication = true);

// Whether `level` is worth offering for a waterfall this tall on this display. A level is withdrawn
// when it would leave fewer than `minRows` rows - a handful of thick colour bands is not a waterfall
// - or when its rows would come out no taller than Fill's, where it would draw Fill's picture under
// another number. Fill and the folds always fit: they keep every row the height can hold.
bool speedLevelFits(int level, int pixelRows, int minRows, qreal dpr, qreal framebufferPerPanel);

// The level `delta` places from `level`, walking past the ones this window is too short for and
// stopping where it runs out rather than landing on one that does not fit.
int stepSpeedLevel(int level, int delta, int pixelRows, int minRows, qreal dpr, qreal framebufferPerPanel);

// The sub-row scroll residual, in texture-V units, to ADD to V (so <= 0, like rowShiftFor).
//
// WHY: a row arrives every 1/lineRate seconds - about 66 ms at 15 Hz - and the ring's write row
// jumps a whole row the instant it does. At Fill that jump is one physical pixel and nobody can see
// it; at SPEED 1/12 it is twelve, so the picture stands still for four display refreshes and then
// lurches twelve pixels, fifteen times a second. That is the stutter.
//
// So the ring advances immediately and the shader is handed a residual that starts at the whole
// distance just jumped and closes to zero over the measured row interval. The travel is spread
// across every refresh in between, and the picture moves instead of lurching. Returns 0 before a
// rate has been measured and during a pause, where animating against a guess would be worse than
// not animating at all.
//
// Capped at `maxLagRows` because that is all the shader reserves below the oldest visible row. A
// larger residual drags V past what the tap clamp allows, which pins every tap to one row and draws
// the whole waterfall as vertical streaks of a single spectrum - seen on the bench on 2026-11-26
// when the caller accumulated a row per frame instead of replacing it. The cap stays so no caller
// can do that again; what changed is that a caller which legitimately advances several rows at once
// (duplication: rowsPerFrame rows per frame) says so, and reserves the matching slack in the shader.
// Left at the default the behaviour is exactly as it was.
inline constexpr int MaxScrollLagRows = 2;
// No cap may exceed this, whatever a caller asks for: beyond it the residual would reach back
// further than any sane ring reserve and the streaks would be back.
inline constexpr int MaxScrollLagCeiling = MaxRowsPerFrame;
float scrollPhaseFor(int rowsAdvanced, int storedRows, double elapsedMs, double msPerRow,
                     int maxLagRows = MaxScrollLagRows);

// Folds one frame's row into the row being built: each byte the larger of the two, so the brightest
// moment of every bin over the frames survives (bytes are palette positions, rising with dBm).
void foldPeak(quint8 *row, const quint8 *frame, int count);

// Oldest row on display, wrapped into [0, storedRows). Excluding the in-flight row is this
// function's job alone: taking writeRow - visibleRows puts the newest drawn row at writeRow - 1.
int oldestVisibleRow(int writeRow, int visibleRows, int storedRows);

// scrollOffset and visibleFraction uniforms for waterfall.vert, which computes
// V = t * visibleFraction + scrollOffset with t spanning 0..1 across the quad.
//
// visibleFraction is deliberately visibleRows/storedRows and NOT (visibleRows - 1)/storedRows.
// The -1 form maps the top pixel to writeRow - 2 once V is snapped, hiding the newest complete row
// and skipping one row entirely. The in-flight guard belongs in oldestVisibleRow, not here.
float scrollOffsetFor(int oldestVisibleRow, int storedRows);
float visibleFractionFor(int visibleRows, int storedRows);

// The row a given pixel ends up sampling — a mirror of waterfall.vert's V computation followed by
// waterfall.frag's snap, which is what makes the mapping testable without a GPU.
//
// MUST be kept in sync with src/dsp/shaders/waterfall.{vert,frag} by hand. Same coupling as
// RhiUtils::WaterfallUniforms, and it exists for the same reason: the alternative is no coverage.
// pixel 0 is the bottom of the waterfall (oldest). viewportHeightPx is the waterfall viewport's
// height in device pixels, which is fractional in general (924 px x 0.6 = 554.4); the pixels drawn
// are those whose centre lies inside it.
int rowForPixel(int pixel, float viewportHeightPx, int writeRow, int visibleRows, int storedRows,
                float rowShift = 0.0f);

// ---- Colour: which dBm lands where in the waterfall palette ----------------------------------
//
// Each waterfall row stores its bins' palette positions under the colour window in effect when the
// row was captured (capturedByteFor), and waterfall.frag passes them through. So a change of REF or
// of the radio's colour range recolours only new rows, as on the K4.
//
// THE COLOUR WINDOW, fitted to Mike's K4D (photos 2026-10-30, WWV, AutoRef, #WBS 14, SCALE 25/50/80;
// correct it here, nowhere else):
//   span   = SCALE                         (the palette covers the spectrum's dB range)
//   bottom = REF - SCALE x #WBS / ColorRangeDivisor
// The K4's waterfall is brighter at a smaller SCALE (25: blue with green speckle; 50: royal blue;
// 80: blue, WWV sidebands green, carrier red), so its window scales with SCALE, and a higher #WBS
// lowers the bottom, brightening everything (manual rev D6, WTR CLRS: "a higher number will use
// brighter colors"). Noise a few dB above REF lands at about 0.47 / 0.41 / 0.39 of QK4's palette at
// SCALE 25 / 50 / 80, matching the photos. Unverified: the #WBS term (all photos were at 14) and
// DefaultColorRangeDb (Mike's radio's value; the factory default is unknown).
constexpr float ColorRangeDivisor = 40.0f;
constexpr int DefaultColorRangeDb = 14;

struct ColorWindow {
    float lowDbm = 0.0f; // dBm at palette position 0
    float spanDb = 1.0f; // dB from position 0 to position 1
};

// The window for a panadapter at refDbm with the radio's colour range (#WBS). A colour range outside
// 5..30 (the -1 sentinel before the radio reports one) uses DefaultColorRangeDb.
ColorWindow colorWindowFor(float refDbm, int scaleDb, int colorRangeDb);

// Palette position 0..1 for a level — what waterfall.frag computes. Mirror only; must be kept in sync
// with the shader by hand, like rowForPixel.
float paletteFractionFor(float dbm, const ColorWindow &window);

// The byte reserved for "no data" (rows not yet written, a cleared history), which the shader draws
// at palette position 0.
constexpr quint8 NoDataByte = 0;

// waterfall.frag's colorLow / colorGain. The shader reads the byte as a normalised 0..1 texel value
// v and computes clamp((v - colorLow) * colorGain, 0, 1). Both widgets send the defaults, which
// pass v through unchanged: rows already hold palette positions.
struct ColorUniforms {
    float colorLow = 0.0f;
    float colorGain = 1.0f;
};

// The byte a waterfall row stores for a level: its palette position under the window in effect when
// the row is captured, scaled to 1..255 (0 stays "no data"). The panadapter draws these with
// pass-through uniforms, so a row keeps the colour it was drawn with: an AutoRef REF step or a #WBS
// change recolours only new rows, as on the K4. Recolouring the whole history live made every
// ~1 dB AutoRef step flash the entire waterfall (bench 2026-10-30).
quint8 capturedByteFor(float dbm, const ColorWindow &window);

// What the shader returns for a stored byte under the given uniforms — the GPU path mirrored end to
// end, so a test can check that capturedByteFor + the shader agree with paletteFractionFor.
float shaderFractionFor(quint8 storedByte, const ColorUniforms &uniforms);

} // namespace WaterfallGeometry

#endif // DSP_WATERFALLGEOMETRY_H
