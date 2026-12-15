#include "dsp/waterfallcolorlut.h"
#include "dsp/waterfallgeometry.h"
#include "dsp/spectrumscale.h"
#include <QSet>
#include <QHash>
#include <QtTest>
#include <algorithm>
#include <cmath>
#include <utility>

// The shaders cannot be unit tested, so these assert the arithmetic that feeds them via the mirror
// in WaterfallGeometry::rowForPixel. The property that matters is that the visible pixels map onto
// exactly the newest visibleRows stored rows — each once, in order, and never the in-flight row.
// PanadapterRhiWidget's MAX_WATERFALL_HISTORY; the slack must always fit inside it.
static constexpr int MAX_HISTORY_FOR_TESTS = 4096;

class TestWaterfallGeometry : public QObject {
    Q_OBJECT

private slots:
    void visibleRowsFollowsPixelHeight();
    void visibleRowsClampsToStoredRows();
    void visibleRowsClampsToMinimum();

    void oldestVisibleWrapsAroundTheRing();

    void visibleFractionCarriesNoOffByOne();

    void everyPixelMapsInsideTheVisibleWindow();
    void topPixelIsTheNewestCompleteRow();
    void inFlightRowIsNeverSampled();
    void mappingIsOntoAndOrdered();
    void mappingHoldsAcrossTheRingWrap();

    // One row per physical pixel when the OS downscales the framebuffer onto the panel.
    void devicePxPerRowHonoursOnlyWholeDownscales();
    void visibleRowsCountsPhysicalPixels();
    void fractionalViewportStaysOneToOne();
    void fractionalScaledModeCountsPanelPixelsNotFramebufferOnes();
    void oneDevicePxRowsShareAPhysicalPixelUnderDownscale();
    void twoDevicePxRowsScrollByWholePhysicalPixels();
    void rowShiftFollowsTheFramebufferParity();
    void shiftedRowsLandOnPhysicalPixelsAtDpr3();

    // SPEED: seconds of history on screen.
    void speedFillIsTodaysOneRowPerPixel();
    void speedEveryStepDiffersFromItsNeighbour();
    void speedPlanIsExactAndIndependentOfTheRate();
    void speedSecondsFollowHeightAndRate();
    void speedStepsAndLabels();
    void foldKeepsEachBinsPeak();

    // Resolution independence: the same setting must look the same on every display.
    void fastStepsAreMultiplesOfFillOnEveryDisplay();
    void theLadderRampsByTheSameFactorOnEveryDisplay();
    void fillStaysOneRowPerPhysicalPixelOnEveryDisplay();
    void speedLadderShortensForAShortWindow();
    void aWithdrawnLevelStillDrawsAndIsNeverRewritten();
    void scrollPhaseClosesOverTheRowInterval();
    void aRowCountChangePreservesTheHistory();
    void fasterRowsAreWholePixelsTall();
    void everyDisplayAndSplitSweep();
    void namedGeometriesNeverRegress();

    // SPEED above Fill: duplicating frames instead of magnifying rows.
    void duplicationTravelsExactlyAsFarAsMagnification();
    void duplicationKeepsRowsPanelNativeWhereAWholeNumberFits();
    void duplicationLeavesFillAndTheFoldsAlone();
    void theTapSlackAlwaysCoversTheWholeAdvance();
    void aFractionalRowRateAveragesOutExactly();

    // Colour window (WaterfallGeometry::colorWindowFor and the shader mirror).
    void noiseAtRefIsMidBlueNotBlack();
    void oldRefScaleWindowDrewNoiseBlack();
    void higherColorRangeIsBrighter();
    void unknownColorRangeUsesDefault();
    void noDataDrawsAtPaletteBottom();
    void capturedRowsKeepTheirColourWhenRefSteps();
    void smallerScaleIsBrighterLikeTheK4();
};

namespace {
struct Rgb {
    int r, g, b;
};

// The real table the waterfall draws with, at the position the shader would sample (nearest entry).
Rgb lutAt(float fraction) {
    QVector<quint8> lut;
    RhiUtils::generateWaterfallColorLUT(lut);
    const int i = qBound(0, static_cast<int>(std::lround(fraction * (RhiUtils::COLOR_LUT_SIZE - 1))),
                         RhiUtils::COLOR_LUT_SIZE - 1);
    return Rgb{lut[i * 4 + 0], lut[i * 4 + 1], lut[i * 4 + 2]};
}

bool isBlue(const Rgb &c) {
    return c.b >= 100 && c.r == 0 && c.g < c.b;
}

// Through the GPU path: the byte a row captures for a level, then the shader's pass-through uniforms.
float drawnFraction(float dbm, float refDbm, int colorRangeDb, int scaleDb = 80) {
    const auto window = WaterfallGeometry::colorWindowFor(refDbm, scaleDb, colorRangeDb);
    return WaterfallGeometry::shaderFractionFor(WaterfallGeometry::capturedByteFor(dbm, window),
                                                WaterfallGeometry::ColorUniforms{});
}
} // namespace

void TestWaterfallGeometry::visibleRowsFollowsPixelHeight() {
    QCOMPARE(WaterfallGeometry::visibleRowsFor(770.0f, 2048, 64), 770);
    QCOMPARE(WaterfallGeometry::visibleRowsFor(1540.0f, 2048, 64), 1540);
    // Rounds rather than truncates, so a half-pixel does not silently cost a row.
    QCOMPARE(WaterfallGeometry::visibleRowsFor(769.6f, 2048, 64), 770);
}

void TestWaterfallGeometry::visibleRowsClampsToStoredRows() {
    // Clamps to storedRows - 1, not storedRows: one row is always reserved for the write head, or
    // the window wraps onto the whole ring and the in-flight row reappears at the bottom. Past the
    // clamp pxPerRow goes fractional and the vertical blur returns, which the diagnostic reports.
    QCOMPARE(WaterfallGeometry::visibleRowsFor(4000.0f, 2048, 64), 2047);
}

void TestWaterfallGeometry::visibleRowsClampsToMinimum() {
    QCOMPARE(WaterfallGeometry::visibleRowsFor(10.0f, 2048, 64), 64);
    // A ring smaller than the floor cannot honour the floor; stored rows win.
    QCOMPARE(WaterfallGeometry::visibleRowsFor(10.0f, 32, 64), 31);
}

void TestWaterfallGeometry::oldestVisibleWrapsAroundTheRing() {
    QCOMPARE(WaterfallGeometry::oldestVisibleRow(500, 100, 2048), 400);
    // Write head behind the window start: must wrap forward, not go negative.
    QCOMPARE(WaterfallGeometry::oldestVisibleRow(50, 100, 2048), 1998);
    QCOMPARE(WaterfallGeometry::oldestVisibleRow(0, 100, 2048), 1948);
}

void TestWaterfallGeometry::visibleFractionCarriesNoOffByOne() {
    // The regression this file exists for: the fraction must be visibleRows/storedRows. The old
    // (visibleRows - 1)/storedRows form compressed the window by one row, which the V snap turned
    // into the newest row never being drawn.
    QCOMPARE(WaterfallGeometry::visibleFractionFor(1024, 2048), 0.5f);
    QCOMPARE(WaterfallGeometry::visibleFractionFor(2048, 2048), 1.0f);
}

void TestWaterfallGeometry::everyPixelMapsInsideTheVisibleWindow() {
    const int stored = 2048, visible = 770, writeRow = 1234;
    const int oldest = WaterfallGeometry::oldestVisibleRow(writeRow, visible, stored);

    for (int px = 0; px < visible; ++px) {
        const int row = WaterfallGeometry::rowForPixel(px, visible, writeRow, visible, stored);
        QVERIFY(row >= 0 && row < stored);
        int offset = row - oldest;
        if (offset < 0)
            offset += stored;
        QVERIFY2(offset < visible, qPrintable(QString("pixel %1 -> row %2 outside window").arg(px).arg(row)));
    }
}

void TestWaterfallGeometry::topPixelIsTheNewestCompleteRow() {
    const int stored = 2048, visible = 770, writeRow = 1234;
    const int top = WaterfallGeometry::rowForPixel(visible - 1, visible, writeRow, visible, stored);
    QCOMPARE(top, writeRow - 1);

    // Bottom pixel is the oldest row still on display.
    const int bottom = WaterfallGeometry::rowForPixel(0, visible, writeRow, visible, stored);
    QCOMPARE(bottom, WaterfallGeometry::oldestVisibleRow(writeRow, visible, stored));
}

void TestWaterfallGeometry::inFlightRowIsNeverSampled() {
    const int stored = 2048;
    for (int writeRow : {0, 1, 777, 2047}) {
        for (int visible : {64, 513, 770, 2047}) {
            for (int px = 0; px < visible; ++px) {
                const int row = WaterfallGeometry::rowForPixel(px, visible, writeRow, visible, stored);
                QVERIFY2(row != writeRow, qPrintable(QString("writeRow %1 sampled at pixel %2").arg(writeRow).arg(px)));
            }
        }
    }
}

void TestWaterfallGeometry::mappingIsOntoAndOrdered() {
    const int stored = 2048, visible = 770, writeRow = 1234;
    QSet<int> seen;
    int previousOffset = -1;

    for (int px = 0; px < visible; ++px) {
        const int row = WaterfallGeometry::rowForPixel(px, visible, writeRow, visible, stored);
        QVERIFY2(!seen.contains(row), qPrintable(QString("row %1 drawn twice").arg(row)));
        seen.insert(row);

        int offset = row - WaterfallGeometry::oldestVisibleRow(writeRow, visible, stored);
        if (offset < 0)
            offset += stored;
        QCOMPARE(offset, previousOffset + 1); // strictly ascending, no gaps
        previousOffset = offset;
    }
    QCOMPARE(seen.size(), visible); // onto: every visible row drawn
}

void TestWaterfallGeometry::mappingHoldsAcrossTheRingWrap() {
    const int stored = 2048;
    // writeRow values where the window straddles the end of the ring.
    for (int writeRow : {0, 5, 100, 2040, 2047}) {
        const int visible = 770;
        QSet<int> seen;
        for (int px = 0; px < visible; ++px)
            seen.insert(WaterfallGeometry::rowForPixel(px, visible, writeRow, visible, stored));
        QCOMPARE(seen.size(), visible);
        QVERIFY(!seen.contains(writeRow));
        QCOMPARE(WaterfallGeometry::rowForPixel(visible - 1, visible, writeRow, visible, stored),
                 (writeRow - 1 + stored) % stored);
    }
}

void TestWaterfallGeometry::devicePxPerRowHonoursOnlyWholeDownscales() {
    QCOMPARE(WaterfallGeometry::devicePxPerRowFor(1.0), 1);   // framebuffer is the panel (5K at 2560x1440)
    QCOMPARE(WaterfallGeometry::devicePxPerRowFor(2.0), 2);   // 7680x4320 halved onto a 4K panel
    QCOMPARE(WaterfallGeometry::devicePxPerRowFor(2.015), 2); // within 1%
    QCOMPARE(WaterfallGeometry::devicePxPerRowFor(3.0), 3);
    // Fractional macOS "scaled" modes land on no whole row height: unchanged.
    QCOMPARE(WaterfallGeometry::devicePxPerRowFor(1.125), 1); // 5K panel as "looks like 2880x1620"
    QCOMPARE(WaterfallGeometry::devicePxPerRowFor(1.75), 1);
    QCOMPARE(WaterfallGeometry::devicePxPerRowFor(2.2), 1);
    // Upscaled framebuffer (fewer pixels than the panel) and nonsense.
    QCOMPARE(WaterfallGeometry::devicePxPerRowFor(0.5), 1);
    QCOMPARE(WaterfallGeometry::devicePxPerRowFor(0.0), 1);
}

void TestWaterfallGeometry::visibleRowsCountsPhysicalPixels() {
    // Mike's panadapter, 2026-10-30: output 2092x924 px, spectrumRatio 0.4, on a 4K panel driven
    // with a 7680x4320 framebuffer.
    QCOMPARE(WaterfallGeometry::visibleRowsFor(554.4f, 2048, 64, 1), 554);
    QCOMPARE(WaterfallGeometry::visibleRowsFor(554.4f, 2048, 64, 2), 277);
    // The stored-rows clamp still applies to rows, not pixels.
    QCOMPARE(WaterfallGeometry::visibleRowsFor(8000.0f, 2048, 64, 2), 2047);
}

// The viewport is 554.4 px for 554 rows (pxPerRow 1.0007). That ratio is not a seam: with the V snap
// every whole pixel inside the viewport still resolves to exactly one row, in order, at every
// scroll position — so the fractional height is not what twinkles.
void TestWaterfallGeometry::fractionalViewportStaysOneToOne() {
    const int stored = 2048;
    // DPR 2: 554.4 px for 554 rows. DPR 3 at Mike's 150% interface scale: 831.6 px for 832 rows
    // (pxPerRow 0.9995) — 832 pixel centres lie inside 831.6, so that is still one row per pixel.
    for (const auto &[viewport, visible] : {std::pair{554.4f, 554}, std::pair{831.6f, 832}}) {
        QCOMPARE(WaterfallGeometry::visibleRowsFor(viewport, stored, 64), visible);
        for (int writeRow : {0, 1, 300, 1493, 2047}) {
            const int oldest = WaterfallGeometry::oldestVisibleRow(writeRow, visible, stored);
            for (int px = 0; px < visible; ++px)
                QCOMPARE(WaterfallGeometry::rowForPixel(px, viewport, writeRow, visible, stored),
                         (oldest + px) % stored);
        }
    }
}

// Mike's test configuration, 2026-11-26: a 4K panel driven at 3008x1692, which macOS renders at
// 6016x3384 and the display pipeline scales down to 3840x2160 - a ratio of 1.567, not a whole
// number. Only a whole factor could be honoured before, so this mode fell through to one row per
// FRAMEBUFFER pixel: 0.64 of a panel pixel per row, so about three rows were merged into every two
// panel pixels and that detail was simply gone. Counting PANEL pixels instead gives one row per
// panel pixel, which is the most the display can actually show.
//
// This is only available because the shader reconstructs rows at a continuous phase; with the old
// texel snap a row 1.567 pixels tall alternated between one and two.
void TestWaterfallGeometry::fractionalScaledModeCountsPanelPixelsNotFramebufferOnes() {
    using namespace WaterfallGeometry;
    const qreal ratio = 6016.0 / 3840.0;   // 1.5667, as PanelScale reports it for that mode
    QCOMPARE(devicePxPerRowFor(ratio), 1); // still no whole factor to honour, and none is claimed

    // 809 framebuffer pixels of waterfall is 516 panel pixels, so 516 rows - not 809.
    QCOMPARE(visibleRowsFor(809.0f, 4096, 64, ratio), 516);
    QCOMPARE(visibleRowsFor(809.0f, 4096, 64, 1.0), 809); // native 4K, unchanged

    // The property that matters: never more than one row per panel pixel, at any height, so the
    // display pipeline can no longer merge two rows into one pixel.
    for (float framebufferPx = 100.0f; framebufferPx <= 3300.0f; framebufferPx += 13.0f) {
        const int rows = visibleRowsFor(framebufferPx, 4096, 64, ratio);
        const double panelPx = framebufferPx / ratio;
        QVERIFY2(rows <= static_cast<int>(std::ceil(panelPx)),
                 qPrintable(QStringLiteral("%1 framebuffer px is %2 panel px but asked for %3 rows")
                                .arg(framebufferPx)
                                .arg(panelPx)
                                .arg(rows)));
    }

    // A whole factor is unchanged by the switch to a real-valued ratio.
    QCOMPARE(visibleRowsFor(554.4f, 2048, 64, 2.0), visibleRowsFor(554.4f, 2048, 64, 2));

    // A fast level is PANEL pixels, so a scaled mode cannot move it: the rate is the table's number
    // here exactly as on a native panel. While it was logical pixels this mode made the fastest
    // level 1.91 panel pixels and the step from Fill 1.28x - the uneven ramp Mike photographed.
    for (int level = SpeedLevelFill + 1; level <= SpeedLevelMax; ++level) {
        const float rows = SpeedLevels[static_cast<std::size_t>(level - 1)].rowHeight;
        QVERIFY(std::abs(physicalRowHeightFor(level, 2.0, ratio) - rows) < 1e-4f);
        QVERIFY(std::abs(physicalRowHeightFor(level, 1.0, ratio) - rows) < 1e-4f);
        // And so it is a real step above Fill on this mode too, never withdrawn for collapsing into
        // it - which is what a logical pixel smaller than a panel pixel used to cause.
        QVERIFY(speedLevelFits(level, 800, 64, 1.0, ratio));
    }
}

// The defect: at one device pixel per row under a 2:1 downscale, each physical pixel is two rows
// that the display's scaler blends, and which two changes with every scroll step.
void TestWaterfallGeometry::oneDevicePxRowsShareAPhysicalPixelUnderDownscale() {
    const int stored = 2048, visible = 554, writeRow = 700;
    for (int physical = 0; physical < visible / 2; ++physical) {
        const int lower = WaterfallGeometry::rowForPixel(2 * physical, 554.4f, writeRow, visible, stored);
        const int upper = WaterfallGeometry::rowForPixel(2 * physical + 1, 554.4f, writeRow, visible, stored);
        QVERIFY(lower != upper);
    }
}

// The fix: rows two device pixels tall. Each physical pixel (device pixels 2j, 2j+1 from the bottom,
// which is also the top-aligned pairing because the widget's device height is even at DPR 2) holds
// one row, and one step later every physical pixel holds what the one above it held: a rigid scroll
// by exactly one physical pixel, which the display's downscale leaves untouched.
void TestWaterfallGeometry::twoDevicePxRowsScrollByWholePhysicalPixels() {
    const int stored = 2048;
    const float viewport = 554.4f;
    const int visible = WaterfallGeometry::visibleRowsFor(viewport, stored, 64, 2);
    const int physicalPixels = visible; // 277 whole physical pixels, 554 device pixels

    for (int writeRow : {0, 1, 1000, 2046, 2047}) {
        const int next = (writeRow + 1) % stored;
        for (int physical = 0; physical < physicalPixels; ++physical) {
            const int lower = WaterfallGeometry::rowForPixel(2 * physical, viewport, writeRow, visible, stored);
            const int upper = WaterfallGeometry::rowForPixel(2 * physical + 1, viewport, writeRow, visible, stored);
            QCOMPARE(lower, upper);
            QVERIFY(lower != writeRow);
            if (physical > 0) {
                const int below = WaterfallGeometry::rowForPixel(2 * (physical - 1), viewport, next, visible, stored);
                QCOMPARE(below, lower);
            }
        }
        // Newest complete row on the top physical pixel.
        QCOMPARE(WaterfallGeometry::rowForPixel(2 * physicalPixels - 1, viewport, writeRow, visible, stored),
                 (writeRow - 1 + stored) % stored);
    }
}

void TestWaterfallGeometry::rowShiftFollowsTheFramebufferParity() {
    QCOMPARE(WaterfallGeometry::rowShiftFor(1386, 2), 0.0f);
    QCOMPARE(WaterfallGeometry::rowShiftFor(1131, 2), -0.5f);
    QCOMPARE(WaterfallGeometry::rowShiftFor(1131, 1), 0.0f);
    QCOMPARE(WaterfallGeometry::rowShiftFor(10, 3), -1.0f / 3.0f);
}

// Mike's session, 2026-10-30: DPR 3, waterfall 831.6 px, 7680x4320 framebuffer on a 4K panel (two
// framebuffer rows per physical pixel). For a widget whose bottom edge is at an even and at an odd
// framebuffer row, every physical pixel the waterfall covers completely shows one row, the newest
// complete row is at the top, the write head is never drawn, and one step later every physical
// pixel holds what the one above it held.
void TestWaterfallGeometry::shiftedRowsLandOnPhysicalPixelsAtDpr3() {
    const int stored = 2048, k = 2;
    const float viewport = 831.6f;
    const int pixels = 832; // pixel centres inside the viewport
    for (qint64 bottomRow : {qint64{1386}, qint64{1131}}) {
        const float shift = WaterfallGeometry::rowShiftFor(bottomRow, k);
        int visible = WaterfallGeometry::visibleRowsFor(viewport, stored, 64, k);
        if (shift != 0.0f)
            visible = (std::min)(visible, stored - 2);
        // Physical pixel of device pixel i (0 = bottom): framebuffer row bottomRow - 1 - i, halved.
        auto physicalOf = [&](int i) { return (bottomRow - 1 - i) / k; };

        for (int writeRow : {0, 1, 900, 2047}) {
            const int next = (writeRow + 1) % stored;
            auto row = [&](int i, int w) {
                return WaterfallGeometry::rowForPixel(i, viewport, w, visible, stored, shift);
            };
            for (int i = 0; i < pixels; ++i) {
                QVERIFY(row(i, writeRow) != writeRow);
                if (i + 1 < pixels && physicalOf(i + 1) == physicalOf(i))
                    QCOMPARE(row(i + 1, writeRow), row(i, writeRow));
                // Rigid scroll: the pixel k below now shows this pixel's row.
                if (i >= k)
                    QCOMPARE(row(i - k, next), row(i, writeRow));
            }
            QCOMPARE(row(pixels - 1, writeRow), (writeRow - 1 + stored) % stored);
        }
    }
}

// The K4 shows band noise as mid-blue speckle at its #WBS14 with AutoRef parking REF on the noise.
// Noise a few dB above REF, and its usual +-6 dB excursions, must land in the palette's blue band —
// never in the black dead zone below 0.10 that used to swallow it.
void TestWaterfallGeometry::noiseAtRefIsMidBlueNotBlack() {
    for (float ref : {-129.0f, -110.0f, -95.0f}) {
        const float noise = ref + 3.0f;
        const float f = drawnFraction(noise, ref, 14);
        QVERIFY2(f > 0.10f, qPrintable(QString("noise at %1 is in the black zone (%2)").arg(noise).arg(f)));
        const Rgb mid = lutAt(f);
        QVERIFY2(isBlue(mid), qPrintable(QString("noise drawn %1,%2,%3").arg(mid.r).arg(mid.g).arg(mid.b)));
        // A noise peak stays blue-ish (no green/yellow), a noise trough is darker but the peak is not.
        const Rgb peak = lutAt(drawnFraction(noise + 6.0f, ref, 14));
        QVERIFY(peak.r == 0 && peak.b >= mid.b);
        QVERIFY(lutAt(drawnFraction(noise - 6.0f, ref, 14)).b < mid.b);
    }
    // The fit to Mike's K4 photo of WWV (2026-10-30, REF -106, #WBS 14): the sidebands (~-75 dBm)
    // are green / yellow-green, not red, and only the carrier (~-55 dBm) reaches red.
    const Rgb sideband = lutAt(drawnFraction(-75.0f, -106.0f, 14));
    QVERIFY2(sideband.g == 255 && sideband.r < 128,
             qPrintable(QString("sideband %1,%2,%3").arg(sideband.r).arg(sideband.g).arg(sideband.b)));
    const Rgb carrier = lutAt(drawnFraction(-55.0f, -106.0f, 14));
    QVERIFY2(carrier.r == 255, qPrintable(QString("carrier %1,%2,%3").arg(carrier.r).arg(carrier.g).arg(carrier.b)));
}

// The regression this fixes: palette = REF..REF+SCALE (80 dB) put the same noise at ~0.04.
void TestWaterfallGeometry::oldRefScaleWindowDrewNoiseBlack() {
    const float ref = -110.0f;
    const float oldFraction = SpectrumScale::normalizedForDb(ref + 3.0f, ref, ref + 80.0f);
    const Rgb old = lutAt(oldFraction);
    QCOMPARE(old.r + old.g + old.b, 0);
    QVERIFY(drawnFraction(ref + 3.0f, ref, 14) > oldFraction + 0.25f);
}

// K4 manual rev D6, WTR CLRS: "A higher number will use brighter colors for a given amount of
// waterfall signal intensity."
void TestWaterfallGeometry::higherColorRangeIsBrighter() {
    const float ref = -110.0f;
    for (float dbm = ref - 20.0f; dbm <= ref + 40.0f; dbm += 1.0f) {
        for (int wbs = 5; wbs < 30; ++wbs) {
            const float lo =
                WaterfallGeometry::paletteFractionFor(dbm, WaterfallGeometry::colorWindowFor(ref, 80, wbs));
            const float hi =
                WaterfallGeometry::paletteFractionFor(dbm, WaterfallGeometry::colorWindowFor(ref, 80, wbs + 1));
            QVERIFY(hi >= lo);
        }
    }
    QVERIFY(drawnFraction(ref, ref, 30) > drawnFraction(ref, ref, 5));
}

void TestWaterfallGeometry::unknownColorRangeUsesDefault() {
    const auto def = WaterfallGeometry::colorWindowFor(-110.0f, 80, WaterfallGeometry::DefaultColorRangeDb);
    for (int bad : {-1, 0, 4, 31, 100}) {
        const auto w = WaterfallGeometry::colorWindowFor(-110.0f, 80, bad);
        QCOMPARE(w.lowDbm, def.lowDbm);
        QCOMPARE(w.spanDb, def.spanDb);
    }
    // The hypothesis, stated as numbers so a change to it is a deliberate test edit.
    const auto w = WaterfallGeometry::colorWindowFor(-110.0f, 80, 14);
    QCOMPARE(w.lowDbm, -138.0f); // REF - 2 x #WBS
    QCOMPARE(w.spanDb, 80.0f);   // span = SCALE
}

void TestWaterfallGeometry::noDataDrawsAtPaletteBottom() {
    // The pass-through uniforms both widgets send leave a stored palette position unchanged, and
    // "no data" draws at the bottom of the palette.
    const WaterfallGeometry::ColorUniforms passThrough;
    QCOMPARE(WaterfallGeometry::shaderFractionFor(WaterfallGeometry::NoDataByte, passThrough), 0.0f);
    QCOMPARE(WaterfallGeometry::shaderFractionFor(255, passThrough), 1.0f);
    QVERIFY(std::abs(WaterfallGeometry::shaderFractionFor(128, passThrough) - 128.0f / 255.0f) < 1e-6f);
}

// A row's colour is fixed when it is captured. Through pass-through uniforms the stored byte draws
// at the palette position it was captured with (within one byte), and a later 1 dB AutoRef REF step
// leaves rows already drawn alone - the whole-history flicker seen on the bench.
void TestWaterfallGeometry::capturedRowsKeepTheirColourWhenRefSteps() {
    using namespace WaterfallGeometry;
    const ColorUniforms passThrough{};
    for (float ref : {-130.0f, -110.0f, -106.0f}) {
        const ColorWindow window = colorWindowFor(ref, 80, 14);
        for (float dbm = ref - 20.0f; dbm <= ref + 40.0f; dbm += 0.5f) {
            const quint8 byte = capturedByteFor(dbm, window);
            QVERIFY(byte != NoDataByte);
            QVERIFY(std::abs(shaderFractionFor(byte, passThrough) - paletteFractionFor(dbm, window)) <= 1.0f / 255.0f);
        }
    }
    // The same noise level captured before and after a 1 dB REF step stores different bytes: only the
    // new row changes colour, because the uniforms no longer follow REF.
    const float noise = -104.0f;
    QVERIFY(capturedByteFor(noise, colorWindowFor(-106.0f, 80, 14)) !=
            capturedByteFor(noise, colorWindowFor(-107.0f, 80, 14)));
}

// Mike's K4 photos of WWV at #WBS 14 (2026-10-30): the K4's waterfall is brighter at a smaller
// SCALE - 25: blue with green speckle; 50: royal blue; 80: blue, sidebands green, carrier red.
// Noise a few dB above REF climbs the palette as SCALE shrinks, and its +6 dB peaks reach green
// only at SCALE 25.
void TestWaterfallGeometry::smallerScaleIsBrighterLikeTheK4() {
    const float ref = -108.0f, noise = ref + 3.0f;
    const float at25 = drawnFraction(noise, ref, 14, 25);
    const float at50 = drawnFraction(noise, ref, 14, 50);
    const float at80 = drawnFraction(noise, ref, 14, 80);
    QVERIFY(at25 > at50 && at50 > at80);
    QVERIFY(isBlue(lutAt(at50)) && isBlue(lutAt(at80)));
    const Rgb peak25 = lutAt(drawnFraction(noise + 6.0f, ref, 14, 25));
    QVERIFY2(peak25.g >= 128,
             qPrintable(QString("SCALE 25 noise peak %1,%2,%3").arg(peak25.r).arg(peak25.g).arg(peak25.b)));
    const Rgb peak80 = lutAt(drawnFraction(noise + 6.0f, ref, 14, 80));
    QVERIFY(peak80.g < 128);
    QCOMPARE(WaterfallGeometry::colorWindowFor(ref, 25, 14).spanDb, 25.0f);
}

// Fill (the default) is exactly the waterfall before SPEED existed: one row per pixel row, one
// frame per row, whatever the line rate.
void TestWaterfallGeometry::speedFillIsTodaysOneRowPerPixel() {
    using namespace WaterfallGeometry;
    for (int rows : {64, 300, 607, 2047}) {
        const SpeedPlan fill = speedPlanFor(rows, SpeedLevelFill, 1.0, 1.0);
        QCOMPARE(fill.visibleRows, rows);
        QCOMPARE(fill.framesPerRow, 1);
        QCOMPARE(fill.pixelRowsPerRow, 1.0f);
    }
}

// Every step draws something different from the one beside it, at any window height. That is the
// point of choosing the row height directly instead of rounding a number of seconds to it: the old
// ladder put several of its steps on the identical picture (25 s and 30 s both landed on 2 pixel
// rows per row at Mike's geometry) and left nothing at all between 23 s and 46 s.
void TestWaterfallGeometry::speedEveryStepDiffersFromItsNeighbour() {
    using namespace WaterfallGeometry;
    for (int rows : {200, 607, 693, 1100}) {
        for (const qreal dpr : {1.0, 2.0}) {
            int previous = -1;
            for (int level = SpeedLevelMin; level <= SpeedLevelMax; ++level) {
                if (!speedLevelFits(level, rows, 2, dpr, 1.0))
                    continue; // withdrawn here; the ladder is shorter, not duplicated
                const SpeedPlan plan = speedPlanFor(rows, level, dpr, 1.0);
                // The rate a frame is written at is part of the picture: above Fill the levels
                // differ by how many rows one frame covers, where they used to differ by
                // visibleRows. Quantised to hundredths so a float comparison cannot call two
                // genuinely equal plans different.
                const int signature = (plan.visibleRows * 100 + plan.framesPerRow) * 10000 +
                                      int(std::lround(plan.rowsPerFrameExact * 100.0f));
                QVERIFY2(signature != previous, qPrintable(QStringLiteral("level %1 draws the same as the one "
                                                                          "before it at %2 rows, dpr %3")
                                                               .arg(level)
                                                               .arg(rows)
                                                               .arg(dpr)));
                previous = signature;
            }
        }
    }
}

// The plan is exact, with no measured rate in it, so there is no boundary for it to hop across.
// The bench defect of 2026-11-25: 693 rows, 30 s and 14.9 Hz put the old ratio at 1.55 against a
// rounding boundary at 1.50, and the waterfall jumped up the screen and back down as the measured
// rate wandered. A plan that never sees the rate cannot do it.
void TestWaterfallGeometry::speedPlanIsExactAndIndependentOfTheRate() {
    using namespace WaterfallGeometry;
    for (int level = SpeedLevelMin; level <= SpeedLevelMax; ++level) {
        const SpeedPlan plan = speedPlanFor(693, level, 1.0, 1.0);
        const SpeedLevel &entry = SpeedLevels[static_cast<std::size_t>(level - 1)];
        // What one frame travels: the drawn height times the rows it is written into, on average -
        // a fractional rate writes an extra row every few frames rather than drawing a taller one.
        const float travelled = plan.pixelRowsPerRow * plan.rowsPerFrameExact;
        if (entry.framesPerRow > 1) {
            QCOMPARE(plan.visibleRows, 693);
            QCOMPARE(plan.pixelRowsPerRow, 1.0f);
            QCOMPARE(plan.framesPerRow, entry.framesPerRow);
        } else {
            QCOMPARE(plan.framesPerRow, 1);
            const float height = physicalRowHeightFor(level, 1.0, 1.0);
            QVERIFY(std::abs(travelled - height) < 1e-4f);
            // Rows are what is DRAWN and frames are what is captured, and duplication separates
            // the two: it draws every pixel row and divides the frames among them. The moments on
            // screen stay what the row height says, to within the one frame integer division
            // leaves at the oldest edge (where magnification clips a part-row instead).
            QCOMPARE(plan.visibleRows, qRound(693.0 / plan.pixelRowsPerRow));
            const int wanted = height <= 1.001f ? 693 : qRound(693.0 / height);
            QVERIFY(std::abs(framesOnScreen(plan) - wanted) <= 1);
        }
        QVERIFY(plan.visibleRows >= 2 && plan.visibleRows <= 693);
        QVERIFY(plan.framesPerRow >= 1 && plan.framesPerRow <= MaxFramesPerRow);
    }
}

// The seconds on the label are the seconds the plan actually shows, and they follow the window
// height and the measured rate rather than being the thing stored.
void TestWaterfallGeometry::speedSecondsFollowHeightAndRate() {
    using namespace WaterfallGeometry;
    // Mike's bench geometry: 693 rows at 14.9 Hz. These are DIAGNOSTIC numbers - the SPEED key
    // shows a bare level, precisely because these move with the height and the rate.
    QCOMPARE(qRound(secondsOnScreen(693, SpeedLevelFill, 14.9, 1.0, 1.0)), 47);
    QCOMPARE(qRound(secondsOnScreen(693, 1, 14.9, 1.0, 1.0)), 93);              // the 2x fold
    QCOMPARE(qRound(secondsOnScreen(693, 3, 14.9, 1.0, 1.0)), 23);              // 2 rows per frame
    QCOMPARE(qRound(secondsOnScreen(693, 5, 14.9, 1.0, 1.0)), 6);               // 8 rows per frame
    QCOMPARE(qRound(secondsOnScreen(346, SpeedLevelFill, 14.9, 1.0, 1.0)), 23); // half the window
    // Nothing is claimed before the rate is known, or with no window.
    QCOMPARE(secondsOnScreen(693, SpeedLevelMax, 0.0, 1.0, 1.0), 0.0);
    QCOMPARE(secondsOnScreen(0, SpeedLevelMax, 14.9, 1.0, 1.0), 0.0);
}

void TestWaterfallGeometry::speedStepsAndLabels() {
    using namespace WaterfallGeometry;
    // Five levels, slowest first: one 2x fold, Fill, then three faster steps, each exactly twice
    // the one below. Trimmed from ten on 2026-12-03 - the levels above covered 10 s down to under
    // 2 s, faster than anything can be read and five more presses to get past - and reshaped the
    // same day so the slowest level was not 108 s and every step was the same factor.
    QCOMPARE(SpeedLevelMin, 1);
    QCOMPARE(SpeedLevelMax, 5);
    QCOMPARE(SpeedLevelFill, 2);
    QCOMPARE(SpeedLevels[static_cast<std::size_t>(SpeedLevelFill - 1)].framesPerRow, 1);
    QCOMPARE(SpeedLevels[static_cast<std::size_t>(SpeedLevelFill - 1)].rowHeight, 1.0f);

    // Folds below Fill, magnifications above, and they only ever get faster going up.
    for (int level = SpeedLevelMin; level < SpeedLevelFill; ++level)
        QVERIFY(SpeedLevels[static_cast<std::size_t>(level - 1)].framesPerRow > 1);
    // Above Fill: one frame per row, and panel pixels - every level in the same unit as Fill, so
    // one press is worth the same factor on every display (2026-12-03).
    for (int level = SpeedLevelFill + 1; level <= SpeedLevelMax; ++level) {
        const SpeedLevel &entry = SpeedLevels[static_cast<std::size_t>(level - 1)];
        QCOMPARE(entry.framesPerRow, 1);
        QVERIFY(entry.rowHeight > SpeedLevels[static_cast<std::size_t>(level - 2)].rowHeight);
        QVERIFY(entry.rowHeight > 1.0f); // a real step above Fill, on any display
    }
    // One fold, and it is the slowest level there is.
    QCOMPARE(SpeedLevelFill - SpeedLevelMin, 1);
    QVERIFY(SpeedLevels[0].framesPerRow > SpeedLevels[1].framesPerRow);

    // Anything off the ladder reads as Fill, so an older build's saved value lands somewhere sane.
    for (const int outside : {0, -1, -4, 6, 10, 30, 120})
        QCOMPARE(clampSpeedLevel(outside), SpeedLevelFill);
    for (int level = SpeedLevelMin; level <= SpeedLevelMax; ++level)
        QCOMPARE(clampSpeedLevel(level), level);
}

// Folding frames into one row keeps each bin's brightest moment: a one-frame FT8 or CW burst is not
// averaged away when SPEED folds several frames together.
void TestWaterfallGeometry::foldKeepsEachBinsPeak() {
    quint8 row[4] = {10, 200, 30, 0};
    const quint8 burst[4] = {250, 20, 30, 7};
    WaterfallGeometry::foldPeak(row, burst, 4);
    QCOMPARE(row[0], quint8(250));
    QCOMPARE(row[1], quint8(200));
    QCOMPARE(row[2], quint8(30));
    QCOMPARE(row[3], quint8(7));
}

// The spectrum expert's review, 2026-11-02: rows of 1 and 2 px in a pattern fixed on screen made a
// trace change thickness as it scrolled. Faster than Fill, every row covers k pixel rows, or k + 1
// for at most k - 1 of them where the height does not divide (never 1 and 2 alternating).
//
// k now comes from the plan's own row count rather than from the step, because the row height is no
// longer required to be a whole number of pixels: the shader reconstructs rows with a cubic kernel
// at a continuous phase, so a height of 12.16 is drawn as 12.16 instead of alternating 12 and 13 in
// a pattern that slid through the picture. What still has to hold, on any integer pixel grid, is
// that the rows differ by at most one pixel and that every row gets some.
void TestWaterfallGeometry::fasterRowsAreWholePixelsTall() {
    using namespace WaterfallGeometry;
    constexpr int kStored = 2048;
    for (int height : {200, 450, 607, 1100}) {
        for (int level = SpeedLevelMin; level <= SpeedLevelMax; ++level) {
            {
                const SpeedPlan plan = speedPlanFor(height, level, 1.0, 1.0);
                if (plan.visibleRows >= height)
                    continue; // Fill or folding: one row per pixel row, covered elsewhere
                const int k = height / plan.visibleRows;
                QHash<int, int> pixelsPerRow;
                for (int pixel = 0; pixel < height; ++pixel)
                    ++pixelsPerRow[rowForPixel(pixel, float(height), 900, plan.visibleRows, kStored)];
                QCOMPARE(pixelsPerRow.size(), plan.visibleRows);
                int taller = 0;
                for (const int count : pixelsPerRow) {
                    QVERIFY2(count == k || count == k + 1,
                             qPrintable(QStringLiteral("a row of %1 px with k = %2").arg(count).arg(k)));
                    taller += count == k + 1;
                }
                // Exactly the remainder of the division is a pixel taller - the most even split an
                // integer pixel grid allows, and no alternating pattern beyond one pixel.
                QCOMPARE(taller, height % plan.visibleRows);
            }
        }
    }
}

// Fill means one row per PHYSICAL pixel on every display: the sharpest picture and the longest
// history the panel can hold. A 4K panel is meant to get more of both than a 1080p one, which is
// why Fill's seconds differ between displays and the label says what they came to.
void TestWaterfallGeometry::fillStaysOneRowPerPhysicalPixelOnEveryDisplay() {
    using namespace WaterfallGeometry;
    for (const qreal dpr : {1.0, 1.25, 1.5, 2.0, 3.0}) {
        for (const qreal ratio : {1.0, 2.0}) {
            QCOMPARE(physicalRowHeightFor(SpeedLevelFill, dpr, ratio), 1.0f);
            for (int fold = SpeedLevelMin; fold < SpeedLevelFill; ++fold)
                QCOMPARE(physicalRowHeightFor(fold, dpr, ratio), 1.0f);
            const SpeedPlan plan = speedPlanFor(800, SpeedLevelFill, dpr, ratio);
            QCOMPARE(plan.visibleRows, 800);
            QCOMPARE(plan.pixelRowsPerRow, 1.0f);
        }
    }
}

// The bench defect of 2026-11-26: the step was counted in FRAMEBUFFER pixels, so the identical
// window scrolled at half the speed and held twice the history on a 2x display. Counted in logical
// pixels, a step covers the same visible distance per frame everywhere - which is what the operator
// is judging when they pick a speed.
void TestWaterfallGeometry::fastStepsAreMultiplesOfFillOnEveryDisplay() {
    using namespace WaterfallGeometry;
    // The rule that replaced logical pixels on 2026-12-03. A fast level is a multiple of Fill in
    // PANEL pixels, so its row height is the table's number on every display - no dpr, no panel
    // ratio, nothing an interface scale can move. That is what makes the step from Fill 2x for
    // everyone instead of 2.5x for a 1.25 scale and 1.0x (collapsed into Fill) at 1x.
    for (int level = SpeedLevelFill + 1; level <= SpeedLevelMax; ++level) {
        const float rows = SpeedLevels[static_cast<std::size_t>(level - 1)].rowHeight;
        for (const qreal dpr : {1.0, 1.25, 1.5, 2.0, 2.5, 3.0}) {
            for (const qreal ratio : {1.0, 6016.0 / 3840.0, 2.0}) {
                const QByteArray at =
                    QStringLiteral("level %1 dpr %2 ratio %3").arg(level).arg(dpr).arg(ratio).toUtf8();
                QVERIFY2(std::abs(physicalRowHeightFor(level, dpr, ratio) - rows) < 1e-4f, at.constData());
            }
        }
        // And it is a whole number of panel pixels, so no level needs the write-time fraction at
        // all on a 1.0 interface scale - the fraction is there for the scaled modes.
        QCOMPARE(rows, std::round(rows));
        QVERIFY(rows > 1.0f); // above Fill by construction: it can never collapse into it
    }

    // WHAT THIS GIVES UP, stated so it cannot be lost by accident: a level no longer shows the same
    // seconds on every display density. A denser panel holds more rows, so it holds more history at
    // the same level - which is exactly what Fill and the folds have always done, and the price of
    // every level finally behaving alike.
    const double dense = secondsOnScreen(1000, SpeedLevelMax, 15.0, 2.0, 1.0);
    const double sparse = secondsOnScreen(500, SpeedLevelMax, 15.0, 1.0, 1.0);
    QVERIFY(dense > sparse * 1.9); // twice the panel rows, twice the history
}

// What Mike asked for on 2026-12-03: each press should change the speed by the same factor. The
// ladder's ratios must therefore be identical on every display - which they could not be while the
// step from Fill was worth dpr over the panel ratio.
void TestWaterfallGeometry::theLadderRampsByTheSameFactorOnEveryDisplay() {
    using namespace WaterfallGeometry;
    // Rows per frame at each level: a fold writes one row per framesPerRow frames, a fast level
    // writes rowsPerFrameExact rows per frame.
    const auto rowsPerFrame = [](const SpeedPlan &plan) {
        return double(plan.rowsPerFrameExact) / (std::max)(1, plan.framesPerRow);
    };
    // An exact doubling at every step. The fold side is quantised - only a whole number of frames
    // can be integrated into a row - so a second fold could only have been 3x or 4x, making the
    // first step 1.5x or 2x at a slowest level Mike found too slow either way. One fold leaves the
    // whole ladder on a single factor (2026-12-03).
    const double wanted[] = {2.0, 2.0, 2.0, 2.0};

    for (const qreal dpr : {1.0, 1.25, 1.5, 2.0, 2.5, 3.0}) {
        for (const qreal ratio : {1.0, 6016.0 / 3840.0}) {
            for (const int pixelRows : {541, 693, 1536}) { // 541 is Mike's 60% waterfall
                double previous = 0.0;
                int step = 0;
                for (int level = SpeedLevelMin; level <= SpeedLevelMax; ++level) {
                    const double speed = rowsPerFrame(speedPlanFor(pixelRows, level, dpr, ratio));
                    if (previous > 0.0) {
                        const QByteArray at = QStringLiteral("dpr %1 ratio %2 rows %3 step %4->%5")
                                                  .arg(dpr)
                                                  .arg(ratio)
                                                  .arg(pixelRows)
                                                  .arg(level - 1)
                                                  .arg(level)
                                                  .toUtf8();
                        QVERIFY2(std::abs(speed / previous - wanted[step]) < 1e-6, at.constData());
                        ++step;
                    }
                    previous = speed;
                }
                QCOMPARE(step, 4); // every level present, on every display
            }
        }
    }
}

// A step that would leave a handful of thick colour bands is not a waterfall, so a short window or
// a spectrum-heavy #WFH split gets a SHORTER LADDER rather than settings that cannot work. Fill and
// the folds always fit: they keep every row the height can hold.
void TestWaterfallGeometry::speedLadderShortensForAShortWindow() {
    using namespace WaterfallGeometry;
    constexpr int kMinRows = 64;

    // A tall window at 2x holds the whole ladder.
    for (int level = SpeedLevelMin; level <= SpeedLevelMax; ++level)
        QVERIFY2(speedLevelFits(level, 1512, kMinRows, 2.0, 1.0), qPrintable(QStringLiteral("level %1").arg(level)));

    // Fill and the folds always fit, however short the window.
    for (int level = SpeedLevelMin; level <= SpeedLevelFill; ++level)
        QVERIFY(speedLevelFits(level, 80, kMinRows, 1.0, 1.0));

    // A 150-pixel waterfall holds 64 moments at 2 rows per frame (75) but not at 4 (37). The verdict
    // is the WINDOW's now, not the display's: the same height withdraws the same levels at every
    // dpr, where a logical-pixel ladder withdrew different ones on each.
    for (const qreal dpr : {1.0, 2.0, 2.5}) {
        QVERIFY(speedLevelFits(SpeedLevelFill + 1, 150, kMinRows, dpr, 1.0));  // 2 rows -> 75 moments
        QVERIFY(!speedLevelFits(SpeedLevelFill + 2, 150, kMinRows, dpr, 1.0)); // 4 rows -> 37
        QVERIFY(!speedLevelFits(SpeedLevelMax, 150, kMinRows, dpr, 1.0));      // 8 rows -> 18
        QCOMPARE(stepSpeedLevel(SpeedLevelFill + 1, +1, 150, kMinRows, dpr, 1.0), SpeedLevelFill + 1);
    }
    // The fold never withdraws, however short the window, so there is always a rung below Fill.
    QCOMPARE(stepSpeedLevel(SpeedLevelFill, -1, 150, kMinRows, 1.0, 1.0), SpeedLevelMin);
    QVERIFY(speedLevelFits(SpeedLevelMin, 80, kMinRows, 1.0, 1.0));

    // The first fast level is offered on EVERY display now. At 1x it used to be one logical pixel,
    // which is Fill, so it was withdrawn and a 1x operator lost a rung off the ladder.
    for (const qreal dpr : {1.0, 1.25, 2.0, 2.5}) {
        QVERIFY(speedLevelFits(SpeedLevelFill + 1, 1512, kMinRows, dpr, 1.0));
        QCOMPARE(stepSpeedLevel(SpeedLevelFill, +1, 1512, kMinRows, dpr, 1.0), SpeedLevelFill + 1);
    }

    // Every level the ladder walks onto, at any height and scale, actually leaves a waterfall.
    for (int height = 64; height <= 2047; height += 7) {
        for (const qreal dpr : {1.0, 1.5, 2.0}) {
            int level = SpeedLevelFill;
            for (int i = 0; i < 20; ++i) {
                const int next = stepSpeedLevel(level, +1, height, kMinRows, dpr, 1.0);
                if (next == level)
                    break;
                QVERIFY(speedLevelFits(next, height, kMinRows, dpr, 1.0));
                level = next;
            }
        }
    }
}

// A level the window is too short for is withdrawn from the LADDER, not from the renderer, and the
// saved level is never rewritten behind the operator's back (decided 2026-11-26).
//
// WHY the two floors differ. `speedLevelFits` refuses anything under minRows, so the key will not
// step onto a setting that is no longer a waterfall. `speedPlanFor` has no such floor: a level the
// operator already chose keeps its row height and simply shows fewer rows. The alternative -
// clamping in the plan - would silently pull a saved 9 down to whatever fits on every frame of a
// window drag and hand back a different setting than the one that was set, which is the same mistake
// a431e01 made with the history. Growing the window back restores the level exactly, because nothing
// ever rewrote it.
void TestWaterfallGeometry::aWithdrawnLevelStillDrawsAndIsNeverRewritten() {
    using namespace WaterfallGeometry;
    constexpr int kMinRows = 64;
    constexpr qreal kDpr = 2.0; // immaterial now: a level's rate is the same on any display

    // Tall enough for the whole ladder: both fast levels are offered and their moments on screen
    // are the height over the row height.
    // NB speedPlanFor takes the row count FIRST, unlike every other function here.
    const SpeedPlan tall4 = speedPlanFor(1536, 4, kDpr, 1.0);
    const SpeedPlan tall5 = speedPlanFor(1536, 5, kDpr, 1.0);
    QVERIFY(speedLevelFits(4, 1536, kMinRows, kDpr, 1.0));
    QVERIFY(speedLevelFits(5, 1536, kMinRows, kDpr, 1.0));
    QCOMPARE(framesOnScreen(tall4), 384); // 4 rows per frame
    QCOMPARE(framesOnScreen(tall5), 192); // 8

    // Short window: neither is offered any more, and both still draw - same rate, fewer moments.
    // 120 panel pixels holds 30 moments at 4 rows per frame and 15 at 8, both well under 64.
    QVERIFY(!speedLevelFits(4, 120, kMinRows, kDpr, 1.0));
    QVERIFY(!speedLevelFits(5, 120, kMinRows, kDpr, 1.0));
    const SpeedPlan short5 = speedPlanFor(120, 5, kDpr, 1.0);
    QCOMPARE(framesOnScreen(short5), 15);
    QCOMPARE(short5.pixelRowsPerRow, tall5.pixelRowsPerRow);
    QCOMPARE(short5.rowsPerFrameExact, tall5.rowsPerFrameExact); // same row height, fewer moments
    QCOMPARE(short5.framesPerRow, 1);

    // The level itself survives every clamp on the path from disk to the renderer.
    QCOMPARE(clampSpeedLevel(4), 4);
    QCOMPARE(clampSpeedLevel(5), 5);

    // The key is one-way while it does not fit: + runs off the top and stays put, - skips every
    // level that does not fit and lands on the first that does.
    QCOMPARE(stepSpeedLevel(4, +1, 120, kMinRows, kDpr, 1.0), 4);
    QCOMPARE(stepSpeedLevel(5, +1, 120, kMinRows, kDpr, 1.0), 5);
    QCOMPARE(stepSpeedLevel(5, -1, 120, kMinRows, kDpr, 1.0), SpeedLevelFill); // 4 is too tall as well

    // Grow the window back and the level is exactly what it was - no renumbering, no drift.
    QCOMPARE(speedPlanFor(1536, 5, kDpr, 1.0).visibleRows, tall5.visibleRows);
    QCOMPARE(speedPlanFor(1536, 5, kDpr, 1.0).pixelRowsPerRow, tall5.pixelRowsPerRow);
    QCOMPARE(speedPlanFor(1536, 5, kDpr, 1.0).rowsPerFrameExact, tall5.rowsPerFrameExact);

    // However short the waterfall gets, a withdrawn level still produces a drawable plan: at least
    // two rows, never more rows than pixel rows, and never a row height that drifts with the height.
    for (int height = 2; height <= 2047; height += 7) {
        for (const int level : {SpeedLevelMax - 1, SpeedLevelMax}) {
            const SpeedPlan plan = speedPlanFor(height, level, kDpr, 1.0);
            const QString what = QStringLiteral("level %1 at %2 rows").arg(level).arg(height);
            const float rowHeight = physicalRowHeightFor(level, kDpr, 1.0);
            QVERIFY2(plan.visibleRows >= MinDrawableRows, qPrintable(what));
            QVERIFY2(plan.visibleRows <= height || height < MinDrawableRows, qPrintable(what));
            // Two distinct moments survive however short it gets: duplication gives up rows for
            // drawn height when the window can no longer hold two frames' worth.
            QVERIFY2(framesOnScreen(plan) >= MinDrawableRows || height < MinDrawableRows * rowHeight, qPrintable(what));
            QVERIFY2(std::abs(plan.pixelRowsPerRow * plan.rowsPerFrameExact - rowHeight) < 1e-4f, qPrintable(what));
        }
    }
}

// The stutter fix. The ring jumps a whole row the instant one arrives; the residual starts at that
// whole distance and closes to zero over the row interval, so the travel is spread across the
// display refreshes in between instead of landing in one lurch of `step` pixels.
void TestWaterfallGeometry::scrollPhaseClosesOverTheRowInterval() {
    using namespace WaterfallGeometry;
    constexpr int kStored = 2048;
    const double msPerRow = 1000.0 / 15.0; // ~66.7 ms, Mike's measured rate

    // At the instant the row lands the picture has the whole row still to travel, and it is pulled
    // BACK toward the older rows (negative, like rowShiftFor).
    const float atArrival = scrollPhaseFor(1, kStored, 0.0, msPerRow);
    QCOMPARE(atArrival, -1.0f / kStored);
    // Halfway through the interval, half of it remains.
    QVERIFY(std::abs(scrollPhaseFor(1, kStored, msPerRow / 2.0, msPerRow) - -0.5f / kStored) < 1e-6f);
    // By the end it has closed, and it does not overshoot past it.
    QCOMPARE(scrollPhaseFor(1, kStored, msPerRow, msPerRow), 0.0f);
    QCOMPARE(scrollPhaseFor(1, kStored, msPerRow * 4.0, msPerRow), 0.0f);

    // Several rows at once travel together, but never further back than the slack the shader
    // reserves. Bench 2026-11-26: the caller accumulated a row per frame while restarting the clock,
    // so the residual grew without bound, dragged V through the ring, and the tap clamp pinned every
    // row to one - the waterfall drew as vertical streaks of a single spectrum. The cap means no
    // caller can do that again.
    QCOMPARE(scrollPhaseFor(2, kStored, 0.0, msPerRow), -2.0f / kStored);
    QCOMPARE(scrollPhaseFor(2, kStored, msPerRow * 2.0, msPerRow), 0.0f);
    for (const int runaway : {3, 17, 400, 100000})
        QCOMPARE(scrollPhaseFor(runaway, kStored, 0.0, msPerRow), -float(MaxScrollLagRows) / kStored);

    // Nothing is animated against a guess: before a rate is measured, or with no advance, the
    // picture simply sits where the ring puts it.
    QCOMPARE(scrollPhaseFor(1, kStored, 10.0, 0.0), 0.0f);
    QCOMPARE(scrollPhaseFor(0, kStored, 10.0, msPerRow), 0.0f);
    QCOMPARE(scrollPhaseFor(1, 0, 10.0, msPerRow), 0.0f);

    // Monotone and bounded at every phase, so the picture never jitters backwards.
    float previous = -2.0f;
    for (double ms = 0.0; ms <= msPerRow * 1.5; ms += msPerRow / 32.0) {
        const float phase = scrollPhaseFor(1, kStored, ms, msPerRow);
        QVERIFY(phase >= -1.0f / kStored && phase <= 0.0f);
        QVERIFY(phase >= previous);
        previous = phase;
    }
}

// Resizing the window, dragging the #WFH split or moving to another display changes how many rows
// are on screen - and must NOT throw the history away. Both the pixels and the rows scale with the
// height, so a row stays at the same distance from the newest whatever that height is: a taller
// window REVEALS older rows, a shorter one hides them, and no row is ever redrawn at a scale it was
// not captured at.
//
// This is the gate on a fix that was wrong. a431e01 restarted the history on any row-count change,
// believing a change rescaled the stored rows; it does not, and restarting blanked the waterfall on
// every frame of a window drag. The slide that prompted it was the old plan's rounding boundary
// (693/447 at 1.55 against a boundary at 1.50), which the explicit step removed.
void TestWaterfallGeometry::aRowCountChangePreservesTheHistory() {
    using namespace WaterfallGeometry;
    constexpr int kStored = 2048;
    constexpr int kWrite = 900;

    // Fill: one row per physical pixel, so the newest N rows are the same N rows at any height.
    for (const auto [from, to] :
         {std::pair{809, 693}, std::pair{693, 809}, std::pair{1512, 693}, std::pair{400, 1200}, std::pair{64, 2000}}) {
        for (int distance = 0; distance < (std::min)(from, to); ++distance) {
            const int before = rowForPixel(from - 1 - distance, float(from), kWrite, from, kStored);
            const int after = rowForPixel(to - 1 - distance, float(to), kWrite, to, kStored);
            QCOMPARE(after, before);
        }
    }

    // And at the fast steps, where the rows are taller: the row count scales with the height, so
    // the same row is still the same distance back through the history.
    for (const int level : {5, 6, 7, 10}) {
        for (const auto [from, to] : {std::pair{809, 693}, std::pair{1512, 693}, std::pair{693, 1512}}) {
            const SpeedPlan a = speedPlanFor(from, level, 1.0, 1.0);
            const SpeedPlan b = speedPlanFor(to, level, 1.0, 1.0);
            const int shared = (std::min)(a.visibleRows, b.visibleRows);
            for (int distance = 0; distance < shared; ++distance) {
                // The pixel that sits `distance` rows back from the newest, in each geometry.
                const int pixelA = static_cast<int>((from - 1) - distance * double(from) / a.visibleRows);
                const int pixelB = static_cast<int>((to - 1) - distance * double(to) / b.visibleRows);
                const int before = rowForPixel(pixelA, float(from), kWrite, a.visibleRows, kStored);
                const int after = rowForPixel(pixelB, float(to), kWrite, b.visibleRows, kStored);
                QVERIFY2(after == before, qPrintable(QStringLiteral("level %1, %2 -> %3 rows: distance %4 moved "
                                                                    "from row %5 to row %6")
                                                         .arg(level)
                                                         .arg(from)
                                                         .arg(to)
                                                         .arg(distance)
                                                         .arg(before)
                                                         .arg(after)));
            }
        }
    }
}

namespace {

// What the renderer does with a window, so the sweep exercises the same path as render():
// the split's remainder in framebuffer pixels, then rows at one per panel pixel.
struct Geometry {
    int framebufferHeightPx = 0;
    qreal dpr = 1.0;
    qreal framebufferPerPanel = 1.0;
    int waterfallPercent = 100;

    float waterfallFramebufferPx() const {
        // The remainder of the split, exactly as render() derives it - never a second truncation.
        const float spectrumRatio = static_cast<float>(100 - waterfallPercent) / 100.0f;
        const float spectrum = std::floor(static_cast<float>(framebufferHeightPx) * spectrumRatio);
        return static_cast<float>(framebufferHeightPx) - spectrum;
    }
    int pixelRows(int storedRows, int minRows) const {
        return WaterfallGeometry::visibleRowsFor(waterfallFramebufferPx(), storedRows, minRows, framebufferPerPanel);
    }
};

} // namespace

// The resolution gate. QK4 is developed on one Mac at one resolution; this is what stops that
// machine deciding whether the display is correct. Every combination of window height, device pixel
// ratio, framebuffer-to-panel ratio, #WFH split and SPEED step, against the invariants that have to
// hold for the picture to look the same everywhere.
void TestWaterfallGeometry::everyDisplayAndSplitSweep() {
    using namespace WaterfallGeometry;
    constexpr int kStored = 4096;
    constexpr int kMinRows = 64;
    const double rate = 15.0; // a measured frame rate; the invariants hold at any

    for (const int framebufferHeight : {600, 900, 1080, 1692, 2160, 3384}) {
        for (const qreal dpr : {1.0, 1.25, 1.5, 2.0, 3.0}) {
            for (const qreal ratio : {1.0, 6016.0 / 3840.0, 2.0}) {
                for (const int percent : {0, 25, 50, 75, 100}) {
                    const Geometry g{framebufferHeight, dpr, ratio, percent};
                    const int pixelRows = g.pixelRows(kStored, kMinRows);
                    const QString where = QStringLiteral("fb %1 dpr %2 ratio %3 wfh %4")
                                              .arg(framebufferHeight)
                                              .arg(dpr)
                                              .arg(ratio)
                                              .arg(percent);
                    if (percent == 0)
                        continue; // spectrum only: there is no waterfall to judge

                    // Never more rows than panel pixels, so the display pipeline cannot merge two
                    // rows into one pixel and take the detail with them.
                    QVERIFY2(pixelRows <= static_cast<int>(std::ceil(g.waterfallFramebufferPx() / ratio)),
                             qPrintable(where));
                    // And never clamped by the ring: past that the rows stretch and 1:1 is gone.
                    QVERIFY2(pixelRows < kStored - 1, qPrintable(where + " hit the stored-row ceiling"));

                    for (int level = SpeedLevelMin; level <= SpeedLevelMax; ++level) {
                        const SpeedPlan plan = speedPlanFor(pixelRows, level, dpr, ratio);
                        const QString at = where + QStringLiteral(" level %1").arg(level);

                        QVERIFY2(plan.visibleRows >= 1 && plan.visibleRows <= pixelRows, qPrintable(at));
                        QVERIFY2(plan.framesPerRow >= 1 && plan.framesPerRow <= MaxFramesPerRow, qPrintable(at));
                        QVERIFY2(plan.pixelRowsPerRow >= 1.0f, qPrintable(at));

                        // EVERY level is panel-native: one stored row per panel pixel, whatever
                        // the display and whatever the rate. That was Fill's whole point and is now
                        // the whole ladder's - the sharpest the panel can show, and nothing left for
                        // the renderer to re-scale when the level changes.
                        QCOMPARE(plan.pixelRowsPerRow, 1.0f);
                        QCOMPARE(plan.visibleRows, pixelRows);
                        if (level > SpeedLevelFill) {
                            // A fast level is `rowHeight` LOGICAL pixels per frame, so the picture
                            // travels at rowHeight * rate logical pixels a second on every display.
                            // This is the invariant the framebuffer-pixel version broke: the same
                            // window scrolled at half the speed on a 2x panel.
                            //
                            // A fast level travels its table value in PANEL pixels per frame, on
                            // every display. No dpr, no panel ratio: that independence is what makes
                            // each press of the key worth the same factor everywhere.
                            const double nominal = SpeedLevels[static_cast<std::size_t>(level - 1)].rowHeight;
                            const double panelPxPerSecond = plan.pixelRowsPerRow * plan.rowsPerFrameExact * rate;
                            QVERIFY2(std::abs(panelPxPerSecond - nominal * rate) < 0.01 * nominal * rate,
                                     qPrintable(at + QStringLiteral(" travels %1 panel px/s, not %2")
                                                         .arg(panelPxPerSecond)
                                                         .arg(nominal * rate)));
                        }

                        // Every step the ladder actually offers leaves a waterfall behind.
                        if (speedLevelFits(level, pixelRows, kMinRows, dpr, ratio))
                            QVERIFY2(plan.visibleRows >= kMinRows, qPrintable(at));

                        // The seconds reported are the seconds the plan shows, and are positive
                        // wherever a rate is known.
                        const double seconds = secondsOnScreen(pixelRows, level, rate, dpr, ratio);
                        QVERIFY2(seconds > 0.0, qPrintable(at));

                        // The scroll residual is bounded and closes within one row interval at every
                        // geometry, so the picture can never jitter backwards or stall part-way.
                        const double msPerRow = 1000.0 * plan.framesPerRow / rate;
                        QCOMPARE(scrollPhaseFor(1, kStored, msPerRow, msPerRow), 0.0f);
                        for (double ms = 0.0; ms < msPerRow; ms += msPerRow / 8.0) {
                            const float phase = scrollPhaseFor(1, kStored, ms, msPerRow);
                            QVERIFY2(phase <= 0.0f && phase >= -float(MaxScrollLagRows) / kStored, qPrintable(at));
                        }
                    }
                }
            }
        }
    }
}

// The four geometries that must never regress quietly: the window QK4 opens at, the smallest it
// allows, and both of Mike's test configurations. A sweep can drift away from the cases a person
// actually looks at; these are those cases, by name.
void TestWaterfallGeometry::namedGeometriesNeverRegress() {
    using namespace WaterfallGeometry;
    constexpr int kStored = 4096;
    constexpr int kMinRows = 64;

    struct Named {
        const char *name;
        Geometry geometry;
        const char *offeredLevels; // every level the ladder offers here, slowest first
    };
    // 3008x1692 is a macOS scaled mode on a 4K panel: rendered at 6016x3384, scaled to 3840x2160.
    const Named cases[] = {
        // The scaled mode and 4K native both come to 1296 panel rows: rows are counted in panel
        // pixels, so the fractional mode asks for one row per panel pixel and not per framebuffer
        // pixel. They must keep offering the same ladder as each other.
        {"3008x1692 scaled on 4K, DPR 2, full window, 60% waterfall", {3384, 2.0, 6016.0 / 3840.0, 60}, "1,2,3,4,5"},
        {"3840x2160 native, DPR 1, full window, 60% waterfall", {2160, 1.0, 1.0, 60}, "1,2,3,4,5"},
        {"default window, DPR 2, 60% waterfall", {1200, 2.0, 1.0, 60}, "1,2,3,4,5"},
        // 192 panel rows is too short for the two fastest: 8 px rows would leave 24 frames on
        // screen, under MIN_VISIBLE_ROWS. Losing a step here is expected; losing one above is not.
        {"smallest allowed window, DPR 1, 25% waterfall", {768, 1.0, 1.0, 25}, "1,2,3"},
    };

    for (const auto &[name, g, offeredLevels] : cases) {
        const int pixelRows = g.pixelRows(kStored, kMinRows);
        const QString where = QString::fromLatin1(name);

        // A waterfall worth the name, and never clamped by the ring.
        QVERIFY2(pixelRows >= kMinRows, qPrintable(where + " has too few rows"));
        QVERIFY2(pixelRows < kStored - 1, qPrintable(where + " hit the stored-row ceiling"));

        // Fill fills it, one row per panel pixel.
        const SpeedPlan fill = speedPlanFor(pixelRows, SpeedLevelFill, g.dpr, g.framebufferPerPanel);
        QCOMPARE(fill.visibleRows, pixelRows);
        QCOMPARE(fill.pixelRowsPerRow, 1.0f);

        // At least one step faster than Fill is offered in every one of them: a window this size
        // must be able to speed up, or the ladder's floor is too aggressive.
        QVERIFY2(stepSpeedLevel(SpeedLevelFill, +1, pixelRows, kMinRows, g.dpr, g.framebufferPerPanel) !=
                     SpeedLevelFill,
                 qPrintable(where + " offers no step faster than Fill"));

        // Exactly which levels the ladder offers here, by name. This is the assertion that depends on
        // the geometry rather than on the table: a change to the floor, to MIN_VISIBLE_ROWS or to how
        // rows are counted shows up as a step appearing or vanishing on a window a person actually
        // uses, which is what "never regress quietly" means for these four.
        //
        // WHY NOT a speed assertion here: this case used to compute
        // `pixelRowsPerRow * rowsPerFrameExact / (dpr / framebufferPerPanel)` and compare it to
        // `SpeedLevels[6].rowHeight` ("level 7"). Both halves were left over from the ten-level
        // ladder whose fast levels were LOGICAL pixels; 2dfdb49 put every level in PANEL pixels and
        // 3cd69eb cut the table to five entries, which left that subscript one past the end of a
        // five-element std::array — an out-of-bounds read that passed on macOS and failed on Linux,
        // red on development from 2026-12-03 (#216). Dropping the division to match the new unit only
        // makes it a tautology: speedPlanFor derives the height FROM this table, so comparing it back
        // to the table cannot fail (proved — perturbing the table leaves this case green while
        // fastStepsAreMultiplesOfFillOnEveryDisplay, theLadderRampsByTheSameFactorOnEveryDisplay,
        // speedSecondsFollowHeightAndRate and speedLadderShortensForAShortWindow all go red). Those
        // four own the ladder's speed semantics; this one owns the named geometries.
        QStringList offered;
        for (int level = SpeedLevelMin; level <= SpeedLevelMax; ++level)
            if (speedLevelFits(level, pixelRows, kMinRows, g.dpr, g.framebufferPerPanel))
                offered << QString::number(level);
        QCOMPARE(offered.join(QLatin1Char(',')), QString::fromLatin1(offeredLevels));
    }

    // The two configurations Mike compares directly: the scaled mode must no longer ask for more
    // rows than the panel can show, which is what made it look softer than 4K native.
    const Geometry scaled{3384, 2.0, 6016.0 / 3840.0, 60};
    const Geometry native{2160, 1.0, 1.0, 60};
    QCOMPARE(scaled.pixelRows(kStored, kMinRows), native.pixelRows(kStored, kMinRows));
}

// WHY this is the test that matters. Duplication and magnification are two ways to spend the same
// row height, and the whole claim of the change is that only the TIMING of the decision differs -
// nothing about the speed, the seconds on screen, or which levels a window is tall enough for. If
// any of those moved, the operator's ladder would have been re-tuned behind their back while the
// commit message said the fix was about a jolt.
//
// rowsPerFrame x pixelRowsPerRow is the distance one frame travels, and it must equal the row height
// both mechanisms are working from, at every level on every display.
void TestWaterfallGeometry::duplicationTravelsExactlyAsFarAsMagnification() {
    using namespace WaterfallGeometry;
    constexpr int kMinRows = 8;
    int duplicatedLevels = 0;
    for (const int rows : {324, 447, 693, 900, 1536}) {
        for (const qreal dpr : {1.0, 1.5, 2.0, 3.0}) {
            // 6016/3840 is the framebuffer-to-panel ratio of the 3008x1692 scaled mode on a 4K
            // panel (rendered at 6016x3384, scaled down to 3840x2160) - the configuration
            // namedGeometriesNeverRegress pins. 1.2766 is 3840/3008, panel pixels per LOGICAL
            // pixel, which is a different ratio and not what this argument takes.
            for (const qreal fbRatio : {1.0, 6016.0 / 3840.0, 2.0}) {
                for (int level = SpeedLevelMin; level <= SpeedLevelMax; ++level) {
                    const SpeedPlan dup = speedPlanFor(rows, level, dpr, fbRatio, true);
                    const SpeedPlan mag = speedPlanFor(rows, level, dpr, fbRatio, false);
                    const QByteArray at = QStringLiteral("rows %1 dpr %2 fb %3 level %4")
                                              .arg(rows)
                                              .arg(dpr)
                                              .arg(fbRatio)
                                              .arg(level)
                                              .toUtf8();

                    // One frame travels the row height, however it is spent.
                    const float height = physicalRowHeightFor(level, dpr, fbRatio);
                    const float travelled = dup.pixelRowsPerRow * dup.rowsPerFrameExact;
                    QVERIFY2(std::abs(travelled - height) < 1e-4f || dup.framesPerRow > 1, at.constData());
                    QCOMPARE(mag.rowsPerFrame, 1); // magnification never writes a frame twice
                    QVERIFY2(std::abs(mag.pixelRowsPerRow * mag.rowsPerFrameExact - travelled) < 1e-4f, at.constData());

                    // The same moments on screen, so the same seconds at any rate, and the same
                    // verdict on whether the window can hold the level at all.
                    // Duplication floors the frame count where magnification rounds it, so the two
                    // can differ by the single frame at the oldest edge - one clips a part-row, the
                    // other drops it. Anything beyond that would be a re-tuned ladder.
                    QVERIFY2(std::abs(framesOnScreen(dup) - framesOnScreen(mag)) <= 1, at.constData());
                    for (const double rate : {10.0, 15.0, 23.0}) {
                        const double seconds = secondsOnScreen(rows, level, rate, dpr, fbRatio);
                        QVERIFY2(std::abs(seconds - double(framesOnScreen(mag)) * mag.framesPerRow / rate) <=
                                     double(mag.framesPerRow) / rate + 1e-9,
                                 at.constData());
                    }
                    QVERIFY2(speedLevelFits(level, rows, kMinRows, dpr, fbRatio) ==
                                 (physicalRowHeightFor(level, dpr, fbRatio) > 1.0009f
                                      ? framesOnScreen(dup) >= kMinRows
                                      : true), // a fold or Fill: never withdrawn, at any height
                             at.constData());

                    // Never more rows than the height has pixels, and the slack never eats the ring.
                    QVERIFY2(dup.rowsPerFrame >= 1 && dup.rowsPerFrame <= MaxRowsPerFrame, at.constData());
                    QVERIFY2(dup.pixelRowsPerRow >= 1.0f, at.constData());
                    QVERIFY2(tapSlackRowsFor(dup.rowsPerFrameExact) + 1 < MAX_HISTORY_FOR_TESTS, at.constData());
                    if (dup.rowsPerFrameExact > 1.0f)
                        ++duplicatedLevels;
                }
            }
        }
    }
    QVERIFY(duplicatedLevels > 0); // the sweep would prove nothing if it never duplicated
}

// On a 2x display - Mike's, and every Retina Mac - the fast ladder is 2, 3, 4, 6, 8, 12 and 16
// physical pixels, every one a whole number. So duplication covers the ladder outright: the rows
// stay one panel pixel tall, which is also what stops the cubic reconstruction blending two moments
// at the fast steps. A fractional height (1.5 px, which is level 5 at dpr 1) keeps its fraction as
// magnification rather than being rounded, because rounding it would change the speed.
void TestWaterfallGeometry::duplicationKeepsRowsPanelNativeWhereAWholeNumberFits() {
    using namespace WaterfallGeometry;
    // The property the write-time fraction buys, and the reason the jolt is gone rather than merely
    // smaller: a stored row is ONE panel pixel at every level on every display. Nothing is left for
    // the renderer to scale, so a level change cannot touch a row already written - and the cubic
    // reconstruction never blends two moments.
    for (const qreal dpr : {1.0, 1.25, 1.5, 2.0, 2.5, 3.0}) { // 2.5 is Mike's: 2x panel, Auto 1.25
        for (int level = SpeedLevelMin; level <= SpeedLevelMax; ++level) {
            const float rows = SpeedLevels[static_cast<std::size_t>(level - 1)].rowHeight;
            const SpeedPlan plan = speedPlanFor(900, level, dpr, 1.0);
            const QByteArray at = QStringLiteral("dpr %1 level %2").arg(dpr).arg(level).toUtf8();
            QCOMPARE(plan.pixelRowsPerRow, 1.0f); // panel-native: no vertical interpolation at all
            QCOMPARE(plan.visibleRows, 900);      // every pixel row is a real stored row
            QVERIFY2(std::abs(plan.rowsPerFrameExact - rows) < 1e-4f, at.constData());
            QVERIFY2(plan.rowsPerFrame == int(std::ceil(double(rows))), at.constData());
            QCOMPARE(framesOnScreen(plan), int(900 / rows));
        }
    }

    // A fractional rate still has to be spendable, because an interface scale can produce one even
    // though the table's own values are whole. 2.5 rows per frame was Mike's level 4 while the fast
    // side was measured in logical pixels, and it is the case the write-time fraction was built for.
    const SpeedPlan fractional = speedPlanFor(900, SpeedLevelFill, 1.0, 1.0);
    QCOMPARE(fractional.pixelRowsPerRow, 1.0f);
    QCOMPARE(fractional.rowsPerFrameExact, 1.0f);
    QCOMPARE(tapSlackRowsFor(2.5f), 5); // ceil(2.5) + the held row + the kernel's own reach
    QCOMPARE(tapSlackRowsFor(2.0f), 3); // a whole rate holds nothing back
}

// A fractional rate is spent by writing an extra row every few frames. Over any run of frames the
// rows written must average the rate exactly - a drift would be a waterfall running at the wrong
// speed - and no single frame may advance further than the slack the shader reserves.
void TestWaterfallGeometry::aFractionalRowRateAveragesOutExactly() {
    using namespace WaterfallGeometry;
    for (const float exact : {1.0f, 1.25f, 1.5f, 2.0f, 2.5f, 3.0f, 3.75f, 5.0f, 7.5f, 10.0f, 12.75f, 20.0f}) {
        float held = 0.0f;
        int written = 0;
        int widest = 0;
        constexpr int kFrames = 4000;
        for (int frame = 0; frame < kFrames; ++frame) {
            const RowAdvance advance = nextRowAdvance(exact, held);
            const QByteArray at = QStringLiteral("rate %1 frame %2").arg(exact).arg(frame).toUtf8();
            QVERIFY2(advance.rows >= 1, at.constData());        // the ring always moves
            QVERIFY2(advance.heldRows >= 0.0f, at.constData()); // held back, never pushed forward
            QVERIFY2(advance.heldRows < 1.0f, at.constData());  // and under one row, always
            // The advance and the held row together must fit the slack, or the residual would drag
            // V past the tap clamp and draw the waterfall as vertical streaks.
            QVERIFY2(advance.rows + 1 <= tapSlackRowsFor(exact), at.constData());
            written += advance.rows;
            widest = (std::max)(widest, advance.rows);
            held = advance.heldRows;
        }
        const double average = double(written) / kFrames;
        QVERIFY2(std::abs(average - double(exact)) < 1.0 / kFrames + 1e-9,
                 qPrintable(QStringLiteral("rate %1 averaged %2").arg(exact).arg(average)));
        // A whole rate is never dithered: it writes the same count every single frame. A fractional
        // one costs exactly one extra row on the frames that carry the fraction, never two.
        if (std::abs(double(exact) - std::round(double(exact))) < 1e-6)
            QCOMPARE(widest, int(std::lround(double(exact))));
        else
            QCOMPARE(widest, int(std::ceil(double(exact))));
    }

    // A rate below one row per frame cannot exist (Fill is the floor) and must not stall the ring,
    // and a corrupt carry must not push the advance past the slack.
    QCOMPARE(nextRowAdvance(0.0f, 0.0f).rows, 1);
    QCOMPARE(nextRowAdvance(-5.0f, 0.0f).rows, 1);
    QVERIFY(nextRowAdvance(2.5f, 5.0f).rows >= 1);
    QVERIFY(nextRowAdvance(2.5f, 5.0f).heldRows < 1.0f);
}

// The reason levels 1-3 never jolted, pinned so it stays true of them and becomes true of 4-10: a
// fold is a write-time choice, so changing level cannot touch a row already stored. Duplication is
// the same kind of choice. Fill and the folds themselves must come out untouched by the change.
void TestWaterfallGeometry::duplicationLeavesFillAndTheFoldsAlone() {
    using namespace WaterfallGeometry;
    for (const qreal dpr : {1.0, 2.0, 3.0}) {
        for (int level = SpeedLevelMin; level <= SpeedLevelFill; ++level) {
            const SpeedPlan plan = speedPlanFor(693, level, dpr, 1.0);
            QCOMPARE(plan.rowsPerFrame, 1);
            QCOMPARE(plan.pixelRowsPerRow, 1.0f);
            QCOMPARE(plan.visibleRows, 693);
            QCOMPARE(plan.framesPerRow, SpeedLevels[std::size_t(level - 1)].framesPerRow);
            QCOMPARE(tapSlackRowsFor(plan.rowsPerFrameExact), 2); // the slack the shader always reserved
        }
    }
}

// The pairing that drew the waterfall as vertical streaks when it was got wrong (bench, 2026-11-26).
// The residual pulls V back by up to a whole advance; the shader's taps may only reach as far as the
// slack. Duplication makes an advance several rows deep, so if the slack did not grow with it the
// streaks would be straight back - and this time at every fast step, not just in a runaway.
void TestWaterfallGeometry::theTapSlackAlwaysCoversTheWholeAdvance() {
    using namespace WaterfallGeometry;
    constexpr int kStored = 4096;
    const double msPerRow = 1000.0 / 15.0;

    for (const int k : {1, 2, 3, 4, 6, 8, 12, 16, 24, MaxRowsPerFrame}) {
        const int slack = tapSlackRowsFor(float(k));
        QVERIFY2(slack > k, qPrintable(QStringLiteral("k %1").arg(k))); // strictly: the kernel needs its row

        // The deepest the residual ever goes is the whole advance, and that is inside the slack.
        const float deepest = scrollPhaseFor(k, kStored, 0.0, msPerRow, k);
        QCOMPARE(deepest, -float(k) / kStored);
        QVERIFY(std::abs(deepest) * kStored <= float(slack));

        // It closes to zero over the row interval, monotonically and without overshoot - the same
        // guarantee single-row advances have, now over k rows.
        float previous = deepest;
        for (int step = 1; step <= 20; ++step) {
            const float phase = scrollPhaseFor(k, kStored, msPerRow * step / 20.0, msPerRow, k);
            QVERIFY(phase >= previous); // travelling toward 0, never further back
            QVERIFY(phase <= 0.0f);     // and never past it
            previous = phase;
        }
        QCOMPARE(scrollPhaseFor(k, kStored, msPerRow, msPerRow, k), 0.0f);
        QCOMPARE(scrollPhaseFor(k, kStored, msPerRow * 3.0, msPerRow, k), 0.0f);

        // A caller that asks for more than the ceiling is still held to it.
        QCOMPARE(scrollPhaseFor(10000, kStored, 0.0, msPerRow, 10000), -float(MaxScrollLagCeiling) / kStored);
    }

    // Left at the default the cap is what it always was, so Fill and the folds are unaffected.
    QCOMPARE(scrollPhaseFor(9, kStored, 0.0, msPerRow), -float(MaxScrollLagRows) / kStored);
}

QTEST_MAIN(TestWaterfallGeometry)
#include "test_waterfallgeometry.moc"
