#include "panadapter_rhi.h"
#include "logging/logcategories.h"
#include "dsp/bandplanstrip.h"
#include "dsp/poweraverager.h"
#include "dsp/spectrumgeometry.h"
#include "dsp/spectrumscale.h"
#include "dsp/waterfallgeometry.h"
#include "models/radiostate/spectrumdisplaystate.h"
#include "panadapter_constants.h"
#include "dashgeometry.h"
#include "rhi_utils.h"
#include "ui/styling/k4styles.h"
#include "utils/panelscale.h"
#include <QFontMetrics>
#include <QLoggingCategory>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QResizeEvent>
#include <QScreen>
#include <QtMath>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <utility>

namespace {

// The amplitude-axis and frequency-scale labels: readout size, Medium weight, tabular figures.
QFont scaleLabelFont() {
    return K4Styles::Fonts::dataFont(K4Styles::Dimensions::FontSizeReadout, QFont::Medium);
}

// Amplitude axis geometry: margin, label, gap, tick. kHaloPx is the 1 px ring drawHaloText adds.
constexpr qreal kAxisLeftMargin = 4.0;
constexpr qreal kAxisTickGap = 3.0;
constexpr qreal kAxisTickLength = 4.0;
constexpr qreal kHaloPx = 1.0;
// Clear space between neighbouring frequency-scale labels.
constexpr qreal kLabelGapPx = 12.0;

} // namespace

// Transparent overlay widget for dBm/S-unit scale labels
class DbmScaleOverlay : public QWidget {
public:
    DbmScaleOverlay(QWidget *parent = nullptr) : QWidget(parent) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_TranslucentBackground);
    }

    void setDbRange(float minDb, float maxDb) {
        m_minDb = minDb;
        m_maxDb = maxDb;
        update();
    }

    void setUseSUnits(bool useSUnits) {
        if (m_useSUnits != useSUnits) {
            m_useSUnits = useSUnits;
            update();
        }
    }

    // Reserve px at the top: labels that would fall under the band-plan strip are skipped.
    void setTopReserved(int px) {
        if (m_topReserved != px) {
            m_topReserved = px;
            update();
        }
    }

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);

        const QFont scaleFont = scaleLabelFont();
        painter.setFont(scaleFont);

        const int h = height();

        const QFontMetricsF fm(scaleFont, this);
        const qreal textHeight = fm.height();
        // Baseline offset that centres the digits (cap height) on the label's dBm line.
        const qreal baselineOffset = fm.capHeight() / 2.0;

        // WHY labels are placed by value rather than by dividing the widget: S-units sit at fixed
        // dBm (S9 = -73, 6 dB apart), which does not divide the display range. Sampling even
        // divisions and naming whichever S-unit was nearest skipped some and, once clamped at the
        // ends, printed S1 at two different heights. SpectrumScale emits only values that genuinely
        // fall inside the window, already spaced far enough apart to read.
        const auto labels = SpectrumScale::labelsFor(m_minDb, m_maxDb, m_useSUnits, h, fm.lineSpacing());

        const QPen tickHalo(K4Styles::withAlpha(K4Styles::Colors::Black, K4Styles::Colors::Alpha::Halo),
                            1.0 + 2.0 * kHaloPx);
        const QPen tickPen(QColor(K4Styles::Colors::TextPrimary), 1.0);
        for (const auto &label : labels) {
            const float frac = SpectrumScale::normalizedForDb(label.dbm, m_minDb, m_maxDb);
            const qreal yPos = std::round((1.0 - frac) * h);

            // Skip labels that would fall under the band-plan strip.
            if (yPos < m_topReserved)
                continue;
            // Keep the text fully on the widget at both ends.
            if (yPos < textHeight / 2.0 || yPos > h - textHeight / 2.0)
                continue;

            K4Styles::drawHaloText(painter, QPointF(kAxisLeftMargin, yPos + baselineOffset), label.text,
                                   QColor(K4Styles::Colors::TextPrimary));
            // A tick, because labels no longer coincide with the grid: the grid is a fixed-size
            // cell pattern and these sit at physical dBm values, so the two only align by accident.
            // WHY: after the text, not before it — a tick in front of a minus sign read as "--".
            const qreal tickX = kAxisLeftMargin + fm.horizontalAdvance(label.text) + kAxisTickGap;
            const QLineF tick(tickX, yPos + 0.5, tickX + kAxisTickLength, yPos + 0.5);
            painter.setPen(tickHalo);
            painter.drawLine(tick);
            painter.setPen(tickPen);
            painter.drawLine(tick);
        }
    }

private:
    // Always set by the panadapter (setDbRange) before the first paint.
    float m_minDb = static_cast<float>(SpectrumDisplayLimits::RefLevelDefault);
    float m_maxDb = static_cast<float>(SpectrumDisplayLimits::RefLevelDefault + SpectrumDisplayLimits::ScaleDefault);
    bool m_useSUnits = false;
    int m_topReserved = 0;
};

// Transparent overlay widget for frequency scale labels at spectrum/waterfall boundary
class FrequencyScaleOverlay : public QWidget {
public:
    FrequencyScaleOverlay(QWidget *parent = nullptr) : QWidget(parent) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_TranslucentBackground);
    }

    // displayCenter is the frequency at the horizontal centre (SpectrumGeometry::displayCenterHz);
    // it differs from centerFreq only in CW, where the display is offset by the IF shift.
    void setFrequencyRange(qint64 centerFreq, qint64 displayCenter, int spanHz, int labelInterval) {
        m_centerFreq = centerFreq;
        m_displayCenter = displayCenter;
        m_spanHz = spanHz;
        m_labelInterval = labelInterval;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override {
        if (m_spanHz <= 0)
            return;

        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setRenderHint(QPainter::TextAntialiasing);

        const QFont scaleFont = scaleLabelFont();
        painter.setFont(scaleFont);

        const QFontMetricsF fm(scaleFont, this);
        const qreal w = width();
        // The digits' cap height is centred on the spectrum/waterfall boundary, which runs through
        // the middle of this overlay.
        const qreal baselineY = height() / 2.0 + fm.capHeight() / 2.0;

        // In CW the display centre is offset by the IF shift so the VFO marker appears centred.
        // Labels show dial-equivalent frequencies (round kHz values) positioned via the
        // shifted RF coordinate system so CW operators can read tuning positions directly.
        const qint64 cwOffset = m_displayCenter - m_centerFreq;
        qint64 startFreq = m_displayCenter - m_spanHz / 2;

        // Compute dial-equivalent frequency range for label iteration
        qint64 dialStart = startFreq - cwOffset;
        qint64 dialEnd = dialStart + m_spanHz;

        // First round dial frequency on a multiple of `step` at or after the left edge.
        const auto firstOnStep = [dialStart](qint64 step) {
            qint64 first = (dialStart / step) * step;
            return first < dialStart ? first + step : first;
        };

        // One step for the whole scale, wide enough for the widest label in view, so labels stay on
        // grid lines and evenly spaced.
        qreal widestLabel = 0.0;
        for (qint64 f = firstOnStep(m_labelInterval); f <= dialEnd; f += m_labelInterval)
            widestLabel = std::max(widestLabel, fm.horizontalAdvance(formatFrequency(f)));
        const qint64 interval =
            SpectrumGeometry::frequencyLabelStepHz(m_labelInterval, m_spanHz, w, widestLabel, kLabelGapPx);
        const qint64 firstDialLabel = firstOnStep(interval);

        for (qint64 dialFreq = firstDialLabel; dialFreq <= dialEnd; dialFreq += interval) {
            // Position using RF coordinate system (add CW offset back)
            qint64 rfFreq = dialFreq + cwOffset;
            const qreal normalized = static_cast<qreal>(rfFreq - startFreq) / static_cast<qreal>(m_spanHz);
            const qreal x = std::round(normalized * w);

            // Label text shows the dial frequency
            const QString label = formatFrequency(dialFreq);
            const qreal textWidth = fm.horizontalAdvance(label);

            // Center text horizontally on the frequency position, on a whole pixel
            const qreal textX = std::round(x - textWidth / 2.0);

            // Skip a label the widget edge would cut (the halo needs 1 px too)
            if (textX < 2 + kHaloPx || textX + textWidth > w - 2 - kHaloPx)
                continue;

            K4Styles::drawHaloText(painter, QPointF(textX, baselineY), label, QColor(K4Styles::Colors::TextPrimary));
        }
    }

private:
    // Format frequency as MHz string with adaptive decimal places
    // Narrow spans need more precision to avoid duplicate labels
    QString formatFrequency(qint64 freqHz) const {
        double freqMHz = freqHz / 1000000.0;
        // Use 4 decimals for spans <= 20 kHz, 3 decimals for wider spans
        int decimals = (m_spanHz <= 20000) ? 4 : 3;
        return QString::number(freqMHz, 'f', decimals);
    }

    qint64 m_centerFreq = 0;
    qint64 m_displayCenter = 0;
    int m_spanHz = 10000;
    int m_labelInterval = 1000;
};

// Band-plan strip across the top of the panadapter: one row of mode segments with the band name
// pinned as a tag, hatched where the screen runs past the band edge, and calling-frequency marker
// ticks. Placement is decided by BandPlanStrip::layout; this only paints it.
class BandPlanOverlay : public QWidget {
public:
    static constexpr int kStripH = 18;

    BandPlanOverlay(QWidget *parent = nullptr) : QWidget(parent) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_TranslucentBackground);
    }

    // viewStartHz is the frequency at the left edge, from the same display centre as the
    // frequency-scale overlay so segments line up with the labels below.
    void setData(qint64 viewStartHz, int spanHz, const QString &bandName,
                 const QVector<BandPlan::BandSegment> &segments, const QVector<BandPlan::BandMarker> &markers) {
        m_viewStartHz = viewStartHz;
        m_spanHz = spanHz;
        m_bandName = bandName;
        m_segments = segments;
        m_markers = markers;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override {
        if (m_spanHz <= 0 || m_segments.isEmpty())
            return;

        const int w = width();
        const int h = height();
        QFont labelFont = K4Styles::Fonts::dataFont(K4Styles::Dimensions::FontSizeCaption, QFont::Bold);
        QFont markerFont = K4Styles::Fonts::dataFont(K4Styles::Dimensions::FontSizeCaption, QFont::Bold);
        const QFontMetrics fm(labelFont);
        const QFontMetrics mfm(markerFont);

        const BandPlanStrip::Layout strip = BandPlanStrip::layout(
            m_segments, m_markers, m_bandName, m_viewStartHz, m_spanHz, w,
            [&fm](const QString &text) { return fm.horizontalAdvance(text); },
            [&mfm](const QString &text) { return mfm.horizontalAdvance(text); });

        QPainter painter(this);
        painter.setRenderHint(QPainter::TextAntialiasing);

        for (int i = 0; i < strip.blocks.size(); ++i) {
            const BandPlanStrip::Block &b = strip.blocks[i];
            const QRect rect(b.x1, 0, b.x2 - b.x1, h);
            if (b.kind == BandPlanStrip::BlockKind::Segment) {
                QColor fill = BandPlan::modeColor(b.mode);
                fill.setAlpha(K4Styles::Colors::Alpha::BandPlanSegment); // translucent so the spectrum shows through
                painter.fillRect(rect, fill);
            } else {
                QColor fill(K4Styles::Colors::BandPlanOutOfBand);
                fill.setAlpha(K4Styles::Colors::Alpha::BandPlanOutOfBand);
                painter.fillRect(rect, fill);
                painter.fillRect(
                    rect, QBrush(K4Styles::withAlpha(K4Styles::Colors::White, K4Styles::Colors::Alpha::BandPlanHatch),
                                 Qt::BDiagPattern));
            }
            // WHY a divider as well as a colour change: the labels and these lines carry the
            // boundaries, so the strip still reads for a red-green colour-blind operator.
            if (i > 0) {
                painter.setPen(K4Styles::withAlpha(K4Styles::Colors::White, K4Styles::Colors::Alpha::BandPlanDivider));
                painter.drawLine(b.x1, 0, b.x1, h);
            }
        }

        painter.setFont(labelFont);
        if (strip.tag.visible) {
            const QRect tagRect(strip.tag.x, 0, strip.tag.width, h);
            painter.fillRect(tagRect, QColor(K4Styles::Colors::BandPlanTag));
            painter.setPen(QColor(K4Styles::Colors::TextPrimary));
            painter.drawText(tagRect, Qt::AlignCenter, m_bandName);
        }

        for (const BandPlanStrip::Label &label : strip.labels) {
            const bool outOfBand = strip.blocks[label.block].kind == BandPlanStrip::BlockKind::OutOfBand;
            painter.setPen(outOfBand ? QColor(K4Styles::Colors::TextSecondary) : QColor(K4Styles::Colors::TextPrimary));
            painter.drawText(QRect(label.x, 0, label.width + 2, h), Qt::AlignVCenter | Qt::AlignLeft, label.text);
        }

        // Calling-frequency markers: a hairline and a small downward caret mark the exact spot, so
        // the label reads as a point rather than a section.
        painter.setFont(markerFont);
        for (const BandPlanStrip::Marker &m : strip.markers) {
            painter.setPen(
                QPen(K4Styles::withAlpha(K4Styles::Colors::White, K4Styles::Colors::Alpha::BandPlanMarker), 1));
            painter.drawLine(m.x, 0, m.x, h);

            QPainterPath caret;
            caret.moveTo(m.x - 3.0, 0.5);
            caret.lineTo(m.x + 3.0, 0.5);
            caret.lineTo(m.x, 4.5);
            caret.closeSubpath();
            painter.fillPath(caret,
                             K4Styles::withAlpha(K4Styles::Colors::White, K4Styles::Colors::Alpha::BandPlanCaret));

            if (m.labelVisible) {
                painter.setPen(QColor(K4Styles::Colors::TextPrimary));
                painter.drawText(QRect(m.labelX, 0, m.labelWidth + 2, h), Qt::AlignVCenter | Qt::AlignLeft, m.name);
            }
        }
    }

private:
    qint64 m_viewStartHz = 0;
    int m_spanHz = 10000;
    QString m_bandName;
    QVector<BandPlan::BandSegment> m_segments;
    QVector<BandPlan::BandMarker> m_markers;
};

PanadapterRhiWidget::PanadapterRhiWidget(QWidget *parent) : QRhiWidget(parent) {
    setMinimumHeight(200);
    setMouseTracking(true);
    m_wheelAccumulator.setFilterMomentum(false);

    // Force Metal API on macOS
#ifdef Q_OS_MACOS
    setApi(QRhiWidget::Api::Metal);
#endif

    // Initialize color LUTs
    initColorLUT();    // Waterfall LUT
    initSpectrumLUT(); // Spectrum fill LUT

    // Note: Waterfall data buffer is allocated in initialize() after devicePixelRatio is known

    // Create dBm scale overlay (child widget)
    m_dbmScaleOverlay = new DbmScaleOverlay(this);
    m_dbmScaleOverlay->setDbRange(m_minDb, m_maxDb);
    m_dbmScaleOverlay->show();

    // Create frequency scale overlay (child widget at spectrum/waterfall boundary)
    m_freqScaleOverlay = new FrequencyScaleOverlay(this);
    m_freqScaleOverlay->setFrequencyRange(m_centerFreq, displayCenterHz(), m_spanHz, calculateGridInterval(m_spanHz));
    m_freqScaleOverlay->show();

    // Create band-plan overlay strip (child widget at the top). Hidden until segments are set.
    m_bandPlanOverlay = new BandPlanOverlay(this);
    m_bandPlanOverlay->hide();
}

PanadapterRhiWidget::~PanadapterRhiWidget() {
    // m_gpu's unique_ptrs release the QRhi resources after this body, while the QRhiWidget base and
    // its QRhi are still alive.
}

QRhi *PanadapterRhiWidget::resourcesRhi() const {
    return m_gpu.waterfallTexture ? m_gpu.waterfallTexture->rhi() : nullptr;
}

void PanadapterRhiWidget::resizeEvent(QResizeEvent *event) {
    QRhiWidget::resizeEvent(event);
    updateDbmScaleOverlay();
    updateFreqScaleOverlay();
}

void PanadapterRhiWidget::updateDbmScaleOverlay() {
    if (!m_dbmScaleOverlay)
        return;

    // Position overlay to cover spectrum area only (top portion)
    const int h = height();
    const int spectrumHeight = static_cast<int>(h * m_spectrumRatio);

    // Overlay covers left side of spectrum area; with no spectrum area (#WFH100) there is no axis.
    m_dbmScaleOverlay->setGeometry(0, 0, amplitudeAxisWidthPx(), spectrumHeight);
    m_dbmScaleOverlay->setVisible(spectrumHeight > 0);
    m_dbmScaleOverlay->setDbRange(m_minDb, m_maxDb);
    m_dbmScaleOverlay->raise(); // Ensure it's on top
}

int PanadapterRhiWidget::amplitudeAxisWidthPx() const {
    // WHY "-188 dBm": the widest label the axis can print. Figures are tabular (equal width) on
    // Qt 6.7+; with proportional figures (Qt < 6.7) 8 is among the widest digits.
    const QFontMetricsF fm(scaleLabelFont(), this);
    return qCeil(kAxisLeftMargin + fm.horizontalAdvance(QStringLiteral("-188 dBm")) + kAxisTickGap + kAxisTickLength +
                 kHaloPx);
}

void PanadapterRhiWidget::updateBandPlanOverlay() {
    if (!m_bandPlanOverlay)
        return;
    // The strip is the top of the spectrum area; at #WFH100 there is none.
    const bool active = m_bandPlanVisible && !m_bandPlanSegments.isEmpty() && m_spectrumRatio > 0.0f;
    if (m_dbmScaleOverlay)
        m_dbmScaleOverlay->setTopReserved(active ? BandPlanOverlay::kStripH : 0);
    if (!active) {
        m_bandPlanOverlay->hide();
        return;
    }
    m_bandPlanOverlay->setGeometry(0, 0, width(), BandPlanOverlay::kStripH);
    m_bandPlanOverlay->setData(displayCenterHz() - m_spanHz / 2, m_spanHz, m_bandPlanName, m_bandPlanSegments,
                               m_bandPlanMarkers);
    m_bandPlanOverlay->show();
    m_bandPlanOverlay->raise();
}

void PanadapterRhiWidget::setBandPlan(const QString &bandName, const QVector<BandPlan::BandSegment> &segments,
                                      const QVector<BandPlan::BandMarker> &markers) {
    m_bandPlanName = bandName;
    m_bandPlanSegments = segments;
    m_bandPlanMarkers = markers;
    updateBandPlanOverlay();
}

void PanadapterRhiWidget::setBandPlanVisible(bool visible) {
    if (m_bandPlanVisible != visible) {
        m_bandPlanVisible = visible;
        updateBandPlanOverlay();
    }
}

void PanadapterRhiWidget::updateFreqScaleOverlay() {
    updateBandPlanOverlay(); // band-plan strip refreshes on the same center/span/mode/resize triggers
    if (!m_freqScaleOverlay)
        return;

    const int h = height();
    const int w = width();
    const int spectrumHeight = static_cast<int>(h * m_spectrumRatio);

    // Centred on the boundary between spectrum and waterfall; tall enough for the label font and
    // its halo, measured rather than fixed so it follows the font size.
    const QFontMetricsF fm(scaleLabelFont(), this);
    const int overlayHeight = qCeil(fm.height() + 2.0 * kHaloPx);
    // Kept inside the widget when the boundary is an edge (#WFH0 or #WFH100).
    const int overlayY = std::clamp(spectrumHeight - overlayHeight / 2, 0, (std::max)(0, h - overlayHeight));

    m_freqScaleOverlay->setGeometry(0, overlayY, w, overlayHeight);
    m_freqScaleOverlay->setFrequencyRange(m_centerFreq, displayCenterHz(), m_spanHz, calculateGridInterval(m_spanHz));
    m_freqScaleOverlay->raise(); // Ensure it renders on top
}

void PanadapterRhiWidget::initColorLUT() {
    RhiUtils::generateWaterfallColorLUT(m_colorLUT);
}

void PanadapterRhiWidget::initSpectrumLUT() {
    // Create 256-entry RGBA color LUT for spectrum fill
    // 8-stage: Royal Blue -> Cyan -> Green -> Yellow -> Orange -> Red -> White
    // Noise floor starts at royal blue (more visible color earlier)
    m_spectrumLUT.resize(256 * 4);

    for (int i = 0; i < 256; ++i) {
        float value = i / 255.0f;
        int r, g, b;

        if (value < 0.08f) {
            // Royal Blue (visible noise floor) - start brighter
            float t = value / 0.08f;
            r = 0;
            g = 0;
            b = static_cast<int>(80 + t * 100); // 80-180: royal blue range
        } else if (value < 0.20f) {
            // Royal Blue -> Cyan
            float t = (value - 0.08f) / 0.12f;
            r = 0;
            g = static_cast<int>(t * 200);
            b = static_cast<int>(180 + t * 75); // 180-255
        } else if (value < 0.35f) {
            // Cyan -> Green
            float t = (value - 0.20f) / 0.15f;
            r = 0;
            g = static_cast<int>(200 + t * 55); // 200-255
            b = static_cast<int>(255 * (1.0f - t));
        } else if (value < 0.52f) {
            // Green -> Yellow
            float t = (value - 0.35f) / 0.17f;
            r = static_cast<int>(t * 255);
            g = 255;
            b = 0;
        } else if (value < 0.70f) {
            // Yellow -> Orange -> Red
            float t = (value - 0.52f) / 0.18f;
            r = 255;
            g = static_cast<int>(255 * (1.0f - t));
            b = 0;
        } else {
            // Red -> White (strongest signals)
            float t = (value - 0.70f) / 0.30f;
            r = 255;
            g = static_cast<int>(t * 255);
            b = static_cast<int>(t * 255);
        }

        m_spectrumLUT[i * 4 + 0] = static_cast<quint8>(qBound(0, r, 255));
        m_spectrumLUT[i * 4 + 1] = static_cast<quint8>(qBound(0, g, 255));
        m_spectrumLUT[i * 4 + 2] = static_cast<quint8>(qBound(0, b, 255));
        m_spectrumLUT[i * 4 + 3] = 255;
    }
}

void PanadapterRhiWidget::releaseResources() {
    // QRhiWidget calls this before the QRhi these objects came from is destroyed (a GPU switch, a
    // device loss, moving to another window). They must go now, not in the next initialize().
    m_gpu = {};
    m_rpDesc = nullptr;
    m_rhiInitialized = false;
    m_pipelinesCreated = false;
    m_rhi = nullptr;
}

void PanadapterRhiWidget::initialize(QRhiCommandBuffer *cb) {
    initializeResources(rhi(), cb);
}

void PanadapterRhiWidget::initializeResources(QRhi *current, QRhiCommandBuffer *cb) {
    // WHY compare, not just test a flag: initialize() runs again on every resize with the same
    // QRhi, but also with a different QRhi after a GPU switch, a device loss (Windows TDR, eGPU
    // unplugged) or a grab before the widget is shown. Resources from the old one are unusable.
    if (m_rhi != current) {
        if (m_rhi)
            releaseResources();
        m_rhi = current;
    }
    if (!m_rhi) {
        qCWarning(lcSpectrumRender) << "QRhi is NULL - GPU backend failed to initialize";
        return;
    }
    if (m_rhiInitialized)
        return;

    // Use fixed texture sizes - GPU bilinear filtering handles scaling to display size
    m_textureWidth = BASE_TEXTURE_WIDTH;
    m_waterfallHistory = MAX_WATERFALL_HISTORY;

    // Allocate waterfall data buffer. WHY the qsizetype widening here and at every row offset below:
    // both operands are int, so the product is computed as int and only then widened to the buffer's
    // index type. 4096 x 2048 cannot overflow today, but the cast is what makes that independent of
    // the constants, and it is what CodeQL's cpp/integer-multiplication-cast-to-long asks for.
    m_waterfallData.resize(static_cast<qsizetype>(m_textureWidth) * m_waterfallHistory);
    m_waterfallData.fill(0);
    m_rowTierSpanHz.resize(m_waterfallHistory);
    m_rowTierSpanHz.fill(0.0f);
    // A new texture starts empty (uploaded below), so the ring starts over with it.
    m_waterfallWriteRow = 0;
    m_framesInRow = 0;
    m_waterfallNeedsFullClear = false;

    // Load shaders from compiled .qsb resources
    m_spectrumFillVert = RhiUtils::loadShader(":/shaders/src/dsp/shaders/spectrum_fill.vert.qsb");
    m_spectrumFillFrag = RhiUtils::loadShader(":/shaders/src/dsp/shaders/spectrum_fill.frag.qsb");
    m_waterfallVert = RhiUtils::loadShader(":/shaders/src/dsp/shaders/waterfall.vert.qsb");
    m_waterfallFrag = RhiUtils::loadShader(":/shaders/src/dsp/shaders/waterfall.frag.qsb");
    m_overlayVert = RhiUtils::loadShader(":/shaders/src/dsp/shaders/overlay.vert.qsb");
    m_overlayFrag = RhiUtils::loadShader(":/shaders/src/dsp/shaders/overlay.frag.qsb");

    // Create waterfall texture (single channel for dB values)
    m_gpu.waterfallTexture.reset(m_rhi->newTexture(QRhiTexture::R8, QSize(m_textureWidth, m_waterfallHistory), 1,
                                                   QRhiTexture::UsedAsTransferSource));
    m_gpu.waterfallTexture->create();

    // Create color LUT texture (256x1 RGBA)
    m_gpu.colorLutTexture.reset(m_rhi->newTexture(QRhiTexture::RGBA8, QSize(256, 1)));
    m_gpu.colorLutTexture->create();

    // Create spectrum data texture (1D texture for fragment shader spectrum)
    m_gpu.spectrumDataTexture.reset(m_rhi->newTexture(QRhiTexture::R32F, QSize(m_textureWidth, 1)));
    m_gpu.spectrumDataTexture->create();

    // Create spectrum fill color LUT texture (256x1 RGBA)
    m_gpu.spectrumFillLutTexture.reset(m_rhi->newTexture(QRhiTexture::RGBA8, QSize(256, 1)));
    m_gpu.spectrumFillLutTexture->create();

    // Upload color LUT data (separate LUTs for waterfall and spectrum)
    QRhiResourceUpdateBatch *rub = m_rhi->nextResourceUpdateBatch();
    // Upload waterfall color LUT
    QRhiTextureSubresourceUploadDescription waterfallLutUpload(m_colorLUT.constData(), m_colorLUT.size());
    rub->uploadTexture(m_gpu.colorLutTexture.get(), QRhiTextureUploadEntry(0, 0, waterfallLutUpload));
    // Upload spectrum fill color LUT
    QRhiTextureSubresourceUploadDescription spectrumLutUpload(m_spectrumLUT.constData(), m_spectrumLUT.size());
    rub->uploadTexture(m_gpu.spectrumFillLutTexture.get(), QRhiTextureUploadEntry(0, 0, spectrumLutUpload));

    // Upload initial zeroed waterfall data (prevents uninitialized texture garbage)
    QRhiTextureSubresourceUploadDescription waterfallUpload(m_waterfallData.constData(), m_waterfallData.size());
    rub->uploadTexture(m_gpu.waterfallTexture.get(), QRhiTextureUploadEntry(0, 0, waterfallUpload));

    // Create sampler
    m_gpu.sampler.reset(m_rhi->newSampler(QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::None,
                                          QRhiSampler::ClampToEdge, QRhiSampler::Repeat));
    m_gpu.sampler->create();

    // Waterfall quad (static). Texcoord t spans the full 0..1 and the vertex shader scales it by
    // visibleFraction, so changing how many rows are on screen costs a uniform rather than a
    // rebuilt vertex buffer on the render path.
    float waterfallQuad[] = {
        // position (x, y), texcoord (s, t)
        -1.0f, -1.0f, 0.0f, 0.0f, // bottom-left
        1.0f,  -1.0f, 1.0f, 0.0f, // bottom-right
        1.0f,  1.0f,  1.0f, 1.0f, // top-right
        -1.0f, -1.0f, 0.0f, 0.0f, // bottom-left
        1.0f,  1.0f,  1.0f, 1.0f, // top-right
        -1.0f, 1.0f,  0.0f, 1.0f  // top-left
    };
    m_gpu.waterfallVbo.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, sizeof(waterfallQuad)));
    m_gpu.waterfallVbo->create();
    rub->uploadStaticBuffer(m_gpu.waterfallVbo.get(), waterfallQuad);

    // Overlay VBO: up to 4096 segments × 2 (x,y) floats. Covers the main panadapter overlays
    // (passband edges, markers, mouse QSY, span cursor). Wider than MiniPan because the full
    // panadapter shows more simultaneous overlays.
    constexpr int kOverlayMaxSegments = 4096;
    constexpr int kFloatsPerVertex = 2;
    m_gpu.overlayVbo.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer,
                                            kOverlayMaxSegments * kFloatsPerVertex * sizeof(float)));
    m_gpu.overlayVbo->create();

    // Create uniform buffers
    m_gpu.waterfallUniformBuffer.reset(
        m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(RhiUtils::WaterfallUniforms)));
    m_gpu.waterfallUniformBuffer->create();

    m_gpu.overlayUniformBuffer.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 32));
    m_gpu.overlayUniformBuffer->create();

    // Fullscreen quad (shared by all fragment-shader spectrum styles)
    // Position (x, y) + texCoord (s, t) - covers normalized -1 to 1 range
    float fullscreenQuad[] = {
        // position (x, y), texcoord (s, t)
        -1.0f, -1.0f, 0.0f, 1.0f, // bottom-left (texCoord y=1 = bottom)
        1.0f,  -1.0f, 1.0f, 1.0f, // bottom-right
        1.0f,  1.0f,  1.0f, 0.0f, // top-right (texCoord y=0 = top)
        -1.0f, -1.0f, 0.0f, 1.0f, // bottom-left
        1.0f,  1.0f,  1.0f, 0.0f, // top-right
        -1.0f, 1.0f,  0.0f, 0.0f  // top-left
    };
    m_gpu.fullscreenQuadVbo.reset(
        m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, sizeof(fullscreenQuad)));
    m_gpu.fullscreenQuadVbo->create();
    rub->uploadStaticBuffer(m_gpu.fullscreenQuadVbo.get(), fullscreenQuad);

    // Spectrum amplitude style uniform buffer: 80 bytes (std140 layout)
    // fillBaseColor(16) + fillPeakColor(16) + glowColor(16) + params(16) + viewport(16)
    m_gpu.spectrumFillUniformBuffer.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 80));
    m_gpu.spectrumFillUniformBuffer->create();

    // Separate buffers for passband to avoid GPU buffer conflicts
    m_gpu.passbandVbo.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer, 256 * sizeof(float)));
    m_gpu.passbandVbo->create();

    m_gpu.passbandUniformBuffer.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 32));
    m_gpu.passbandUniformBuffer->create();

    // Separate buffers for marker to avoid conflicts with passband
    m_gpu.markerVbo.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer, 64 * sizeof(float)));
    m_gpu.markerVbo->create();

    m_gpu.markerUniformBuffer.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 32));
    m_gpu.markerUniformBuffer->create();

    // Separate buffers for notch to avoid conflicts with grid (which shares overlay buffers)
    m_gpu.notchVbo.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer,
                                          PanadapterConstants::MaxDashFloats * sizeof(float)));
    m_gpu.notchVbo->create();

    m_gpu.notchUniformBuffer.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 32));
    m_gpu.notchUniformBuffer->create();

    // Secondary VFO passband buffers (for showing other receiver's passband)
    m_gpu.secondaryPassbandVbo.reset(
        m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer, 256 * sizeof(float)));
    m_gpu.secondaryPassbandVbo->create();

    m_gpu.secondaryPassbandUniformBuffer.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 32));
    m_gpu.secondaryPassbandUniformBuffer->create();

    m_gpu.secondaryMarkerVbo.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer, 64 * sizeof(float)));
    m_gpu.secondaryMarkerVbo->create();

    m_gpu.secondaryMarkerUniformBuffer.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 32));
    m_gpu.secondaryMarkerUniformBuffer->create();

    // TX marker buffers (shows TX position when RIT/XIT splits TX from RX)
    m_gpu.txMarkerVbo.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer, 64 * sizeof(float)));
    m_gpu.txMarkerVbo->create();

    m_gpu.txMarkerUniformBuffer.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 32));
    m_gpu.txMarkerUniformBuffer->create();

    // RTTY space tone line buffers (primary VFO)
    m_gpu.rttySpaceVbo.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer,
                                              PanadapterConstants::MaxDashFloats * sizeof(float)));
    m_gpu.rttySpaceVbo->create();
    m_gpu.rttySpaceUniformBuffer.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 32));
    m_gpu.rttySpaceUniformBuffer->create();

    // RTTY space tone line buffers (secondary VFO)
    m_gpu.secRttySpaceVbo.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer,
                                                 PanadapterConstants::MaxDashFloats * sizeof(float)));
    m_gpu.secRttySpaceVbo->create();
    m_gpu.secRttySpaceUniformBuffer.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 32));
    m_gpu.secRttySpaceUniformBuffer->create();

    cb->resourceUpdate(rub);

    m_rhiInitialized = true;
}

void PanadapterRhiWidget::createPipelines() {
    if (m_pipelinesCreated)
        return;

    if (!m_spectrumFillVert.isValid() || !m_spectrumFillFrag.isValid())
        return;

    m_rpDesc = renderTarget()->renderPassDescriptor();

    // Spectrum fill pipeline (LUT-based colors with amplitude brightness)
    {
        m_gpu.spectrumFillSrb.reset(m_rhi->newShaderResourceBindings());
        m_gpu.spectrumFillSrb->setBindings(
            {QRhiShaderResourceBinding::uniformBuffer(0, QRhiShaderResourceBinding::FragmentStage,
                                                      m_gpu.spectrumFillUniformBuffer.get()),
             QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage,
                                                       m_gpu.spectrumDataTexture.get(), m_gpu.sampler.get()),
             QRhiShaderResourceBinding::sampledTexture(2, QRhiShaderResourceBinding::FragmentStage,
                                                       m_gpu.spectrumFillLutTexture.get(), m_gpu.sampler.get())});
        m_gpu.spectrumFillSrb->create();

        m_gpu.spectrumFillPipeline.reset(m_rhi->newGraphicsPipeline());
        m_gpu.spectrumFillPipeline->setShaderStages(
            {{QRhiShaderStage::Vertex, m_spectrumFillVert}, {QRhiShaderStage::Fragment, m_spectrumFillFrag}});

        QRhiVertexInputLayout inputLayout;
        inputLayout.setBindings({{4 * sizeof(float)}});                         // position(2) + texcoord(2)
        inputLayout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float2, 0}, // position
                                   {0, 1, QRhiVertexInputAttribute::Float2, 2 * sizeof(float)}}); // texcoord
        m_gpu.spectrumFillPipeline->setVertexInputLayout(inputLayout);
        m_gpu.spectrumFillPipeline->setTopology(QRhiGraphicsPipeline::Triangles);
        m_gpu.spectrumFillPipeline->setShaderResourceBindings(m_gpu.spectrumFillSrb.get());
        m_gpu.spectrumFillPipeline->setRenderPassDescriptor(m_rpDesc);

        QRhiGraphicsPipeline::TargetBlend blend;
        blend.enable = true;
        blend.srcColor = QRhiGraphicsPipeline::SrcAlpha;
        blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
        m_gpu.spectrumFillPipeline->setTargetBlends({blend});

        m_gpu.spectrumFillPipeline->create();
    }

    // Waterfall pipeline
    {
        m_gpu.waterfallSrb.reset(m_rhi->newShaderResourceBindings());
        m_gpu.waterfallSrb->setBindings(
            {QRhiShaderResourceBinding::uniformBuffer(
                 0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
                 m_gpu.waterfallUniformBuffer.get()),
             QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage,
                                                       m_gpu.waterfallTexture.get(), m_gpu.sampler.get()),
             QRhiShaderResourceBinding::sampledTexture(2, QRhiShaderResourceBinding::FragmentStage,
                                                       m_gpu.colorLutTexture.get(), m_gpu.sampler.get())});
        m_gpu.waterfallSrb->create();

        m_gpu.waterfallPipeline.reset(m_rhi->newGraphicsPipeline());
        m_gpu.waterfallPipeline->setShaderStages(
            {{QRhiShaderStage::Vertex, m_waterfallVert}, {QRhiShaderStage::Fragment, m_waterfallFrag}});

        QRhiVertexInputLayout inputLayout;
        inputLayout.setBindings({{4 * sizeof(float)}});                         // position(2) + texcoord(2)
        inputLayout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float2, 0}, // position
                                   {0, 1, QRhiVertexInputAttribute::Float2, 2 * sizeof(float)}}); // texcoord
        m_gpu.waterfallPipeline->setVertexInputLayout(inputLayout);
        m_gpu.waterfallPipeline->setTopology(QRhiGraphicsPipeline::Triangles);
        m_gpu.waterfallPipeline->setShaderResourceBindings(m_gpu.waterfallSrb.get());
        m_gpu.waterfallPipeline->setRenderPassDescriptor(m_rpDesc);
        m_gpu.waterfallPipeline->create();
    }

    // Overlay pipeline (lines)
    {
        m_gpu.overlaySrb.reset(m_rhi->newShaderResourceBindings());
        m_gpu.overlaySrb->setBindings({QRhiShaderResourceBinding::uniformBuffer(
            0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
            m_gpu.overlayUniformBuffer.get())});
        m_gpu.overlaySrb->create();

        // Separate SRB for passband to avoid buffer conflicts
        m_gpu.passbandSrb.reset(m_rhi->newShaderResourceBindings());
        m_gpu.passbandSrb->setBindings({QRhiShaderResourceBinding::uniformBuffer(
            0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
            m_gpu.passbandUniformBuffer.get())});
        m_gpu.passbandSrb->create();

        // Separate SRB for marker to avoid buffer conflicts with passband
        m_gpu.markerSrb.reset(m_rhi->newShaderResourceBindings());
        m_gpu.markerSrb->setBindings({QRhiShaderResourceBinding::uniformBuffer(
            0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
            m_gpu.markerUniformBuffer.get())});
        m_gpu.markerSrb->create();

        m_gpu.notchSrb.reset(m_rhi->newShaderResourceBindings());
        m_gpu.notchSrb->setBindings({QRhiShaderResourceBinding::uniformBuffer(
            0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
            m_gpu.notchUniformBuffer.get())});
        m_gpu.notchSrb->create();

        // Secondary VFO passband SRBs
        m_gpu.secondaryPassbandSrb.reset(m_rhi->newShaderResourceBindings());
        m_gpu.secondaryPassbandSrb->setBindings({QRhiShaderResourceBinding::uniformBuffer(
            0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
            m_gpu.secondaryPassbandUniformBuffer.get())});
        m_gpu.secondaryPassbandSrb->create();

        m_gpu.secondaryMarkerSrb.reset(m_rhi->newShaderResourceBindings());
        m_gpu.secondaryMarkerSrb->setBindings({QRhiShaderResourceBinding::uniformBuffer(
            0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
            m_gpu.secondaryMarkerUniformBuffer.get())});
        m_gpu.secondaryMarkerSrb->create();

        m_gpu.txMarkerSrb.reset(m_rhi->newShaderResourceBindings());
        m_gpu.txMarkerSrb->setBindings({QRhiShaderResourceBinding::uniformBuffer(
            0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
            m_gpu.txMarkerUniformBuffer.get())});
        m_gpu.txMarkerSrb->create();

        // RTTY space tone SRBs (primary VFO)
        m_gpu.rttySpaceSrb.reset(m_rhi->newShaderResourceBindings());
        m_gpu.rttySpaceSrb->setBindings({QRhiShaderResourceBinding::uniformBuffer(
            0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
            m_gpu.rttySpaceUniformBuffer.get())});
        m_gpu.rttySpaceSrb->create();

        // RTTY space tone SRBs (secondary VFO)
        m_gpu.secRttySpaceSrb.reset(m_rhi->newShaderResourceBindings());
        m_gpu.secRttySpaceSrb->setBindings({QRhiShaderResourceBinding::uniformBuffer(
            0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
            m_gpu.secRttySpaceUniformBuffer.get())});
        m_gpu.secRttySpaceSrb->create();

        m_gpu.overlayLinePipeline.reset(m_rhi->newGraphicsPipeline());
        m_gpu.overlayLinePipeline->setShaderStages(
            {{QRhiShaderStage::Vertex, m_overlayVert}, {QRhiShaderStage::Fragment, m_overlayFrag}});

        QRhiVertexInputLayout inputLayout;
        inputLayout.setBindings({{2 * sizeof(float)}});
        inputLayout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float2, 0}});
        m_gpu.overlayLinePipeline->setVertexInputLayout(inputLayout);
        m_gpu.overlayLinePipeline->setTopology(QRhiGraphicsPipeline::Lines);
        m_gpu.overlayLinePipeline->setShaderResourceBindings(m_gpu.overlaySrb.get());
        m_gpu.overlayLinePipeline->setRenderPassDescriptor(m_rpDesc);

        QRhiGraphicsPipeline::TargetBlend blend;
        blend.enable = true;
        blend.srcColor = QRhiGraphicsPipeline::SrcAlpha;
        blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
        m_gpu.overlayLinePipeline->setTargetBlends({blend});

        m_gpu.overlayLinePipeline->create();

        // Triangle version for filled shapes
        m_gpu.overlayTrianglePipeline.reset(m_rhi->newGraphicsPipeline());
        m_gpu.overlayTrianglePipeline->setShaderStages(
            {{QRhiShaderStage::Vertex, m_overlayVert}, {QRhiShaderStage::Fragment, m_overlayFrag}});
        m_gpu.overlayTrianglePipeline->setVertexInputLayout(inputLayout);
        m_gpu.overlayTrianglePipeline->setTopology(QRhiGraphicsPipeline::Triangles);
        m_gpu.overlayTrianglePipeline->setShaderResourceBindings(m_gpu.overlaySrb.get());
        m_gpu.overlayTrianglePipeline->setRenderPassDescriptor(m_rpDesc);
        m_gpu.overlayTrianglePipeline->setTargetBlends({blend});
        m_gpu.overlayTrianglePipeline->create();
    }

    m_pipelinesCreated = true;
}

void PanadapterRhiWidget::render(QRhiCommandBuffer *cb) {
    // Always clear to the spectrum background even if not initialized (prevents red/garbage)
    if (!m_rhiInitialized) {
        cb->beginPass(renderTarget(), QColor(K4Styles::Colors::SpectrumBackground), {1.0f, 0}, nullptr);
        cb->endPass();
        return;
    }

    // Create pipelines on first render (need render pass descriptor)
    if (!m_pipelinesCreated) {
        createPipelines();
        if (!m_pipelinesCreated) {
            cb->beginPass(renderTarget(), QColor(K4Styles::Colors::SpectrumBackground), {1.0f, 0}, nullptr);
            cb->endPass();
            return;
        }
    }
    Q_ASSERT(resourcesRhi() == m_rhi); // never draw with resources from a QRhi that has gone

    const QSize outputSize = renderTarget()->pixelSize();
    const float w = outputSize.width();
    const float h = outputSize.height();
    const float spectrumHeight = h * m_spectrumRatio;
    const float waterfallHeight = h - spectrumHeight;

    // WHY: when the band-plan strip is shown it occupies the top kStripH logical px of the
    // spectrum. Stop the per-VFO overlays (passband fills, center/TX markers, RTTY dashes) at
    // its lower edge so they read as bounded by the banner instead of bleeding under the
    // translucent strip and looking clipped. kStripH is logical; scale to the physical render
    // surface. Banner off -> overlayTop is 0 and the overlays span the full spectrum as before.
    const bool bandPlanActive = m_bandPlanVisible && !m_bandPlanSegments.isEmpty();
    const float overlayTop =
        bandPlanActive ? static_cast<float>(BandPlanOverlay::kStripH) * static_cast<float>(devicePixelRatioF()) : 0.0f;

    QRhiResourceUpdateBatch *rub = m_rhi->nextResourceUpdateBatch();

    // Full waterfall clear (on disconnect)
    if (m_waterfallNeedsFullClear) {
        QRhiTextureSubresourceUploadDescription fullUpload(m_waterfallData.constData(), m_waterfallData.size());
        rub->uploadTexture(m_gpu.waterfallTexture.get(), QRhiTextureUploadEntry(0, 0, fullUpload));
        m_waterfallNeedsFullClear = false;
    }

    // Update waterfall texture if needed
    const bool rowCommitted = m_waterfallNeedsUpdate && !m_currentSpectrum.isEmpty();
    if (rowCommitted) {
        noteLineCommitted();
        updateWaterfallData();
        m_waterfallNeedsUpdate = false;
        // SPEED slower than Fill folds several frames into one row; the row is uploaded and the ring
        // advanced once it holds them all. Until then it is the write head, which is never drawn.
        if (++m_framesInRow >= m_framesPerRow) {
            m_framesInRow = 0;
            // The ring is about to jump a whole row. Start the clock that closes the picture's
            // remaining travel to zero over the row interval, so the jump is spread across the
            // display refreshes in between instead of landing in one lurch.
            //
            // WHY this is set and not incremented: the clock restarts here too, so the residual
            // always describes the travel of THIS advance, measured from the moment it happened.
            // Incrementing accumulated a row per frame while the clock kept resetting, so the
            // residual grew without bound, dragged V back through the whole ring, and the shader's
            // tap clamp pinned every row to one - the waterfall became vertical streaks of a single
            // spectrum (bench, 2026-11-26). At most one row is committed per render, so this is
            // one advance by construction - of m_rowsPerFrame rows, which is 1 unless the frame is
            // being duplicated.
            //
            // SPEED above Fill duplicates: the frame just built is copied into the next
            // m_rowsPerFrame - 1 ring slots, so it covers that many rows of ONE panel pixel instead
            // of one row drawn that many pixels tall. The height is then a property of the frames as
            // they are written, not of how the ring is drawn, so changing SPEED leaves every row
            // already stored exactly where and as tall as it was - the way the folds (levels 1-3)
            // already behaved, and the lurch Mike reported at every step above 3 on 2026-12-03.
            const int rows = std::clamp(m_rowsPerFrame, 1, WaterfallGeometry::MaxRowsPerFrame);
            quint8 *ring = m_waterfallData.data();
            const quint8 *source = ring + static_cast<qsizetype>(m_waterfallWriteRow) * m_textureWidth;
            for (int copy = 1; copy < rows; ++copy) {
                const int slot = (m_waterfallWriteRow + copy) % m_waterfallHistory;
                std::memcpy(ring + static_cast<qsizetype>(slot) * m_textureWidth, source,
                            static_cast<size_t>(m_textureWidth));
                // The copies hold the same capture as the row they came from, so they carry its
                // tier too. Without this the wrong-scale diagnostic would read 0 Hz for all but
                // one row in every advance and call the whole history unwindowed.
                if (slot < m_rowTierSpanHz.size())
                    m_rowTierSpanHz[slot] = m_waterfallTierSpanHz;
            }
            m_scrollRowsAdvanced = rows;
            m_scrollClock.restart();
            // The run is contiguous in the texture and in the ring, so it uploads as one block -
            // unless it crosses the ring's end, which takes a second block for the wrapped tail.
            const int firstRun = (std::min)(rows, m_waterfallHistory - m_waterfallWriteRow);
            uploadWaterfallRows(rub, m_waterfallWriteRow, firstRun);
            if (firstRun < rows)
                uploadWaterfallRows(rub, 0, rows - firstRun);
            m_waterfallWriteRow = (m_waterfallWriteRow + rows) % m_waterfallHistory;
        }
    }

    // One stored row per physical pixel of waterfall height, so a row is never stretched across
    // several pixels and blended with its neighbours, and each scroll step moves the image by one
    // whole physical pixel. That is one device pixel unless the OS downscales the framebuffer onto
    // the panel (updateDevicePxPerRow). Clamped to what is actually stored: past that the old
    // stretching returns, which the qk4.spectrum.diag geometry line reports as pxPerRow climbing
    // above devicePxPerRow.
    updateDevicePxPerRow();
    const int pixelRows =
        WaterfallGeometry::visibleRowsFor(waterfallHeight, m_waterfallHistory, MIN_VISIBLE_ROWS, m_framebufferPerPanel);
    // SPEED: Fill keeps one row per pixel row; a number of seconds shows fewer, taller rows or folds
    // frames together. Applied to the rows committed from the next frame on.
    // Exact: the SPEED step is already the whole number the plan used to have to round to, so there
    // is no measured rate in it and no boundary for the plan to hop across.
    m_pixelRows = pixelRows;
    const WaterfallGeometry::SpeedPlan plan = WaterfallGeometry::speedPlanFor(
        pixelRows, m_waterfallSpeedLevel, devicePixelRatioF(), m_framebufferPerPanel, duplicateFramesForSpeed());
    // WHY a row-count change keeps the history, where this once restarted it. Both the pixels and
    // the rows scale with the window, so a row stays at the same distance from the newest whatever
    // the height: growing the window REVEALS older rows and shrinking it hides them, and nothing is
    // redrawn at a scale it was not captured at (test_waterfallgeometry's
    // aRowCountChangePreservesTheHistory pins it at Fill and at every fast step). The slide Mike saw
    // on 2026-11-25 was the old plan's rounding boundary - 693/447 sitting at 1.55 against a
    // boundary at 1.50 - which flipped the row height, and with it the whole picture, on the
    // smallest wander in the measured rate. The step is chosen outright now, so there is no boundary
    // left and no reason to throw the history away. Restarting it here instead blanked the waterfall
    // on every frame of a window drag.
    m_visibleRows = plan.visibleRows;
    m_framesPerRow = plan.framesPerRow;
    m_pixelRowsPerRow = plan.pixelRowsPerRow;
    m_rowsPerFrame = plan.rowsPerFrame;
    // Row edges onto the panel's pixel grid. The waterfall's bottom edge is this widget's bottom
    // edge (QRhi viewports are bottom-left), placed in the window's framebuffer: the window's own
    // origin is a whole number of points, so it never shifts the grid; the widget's position inside
    // it does whenever DPR is not a multiple of the row height (DPR 3 with QK4 at 150%).
    const qint64 waterfallBottomRow = std::llround(static_cast<double>(mapTo(window(), QPoint(0, height())).y()) *
                                                   static_cast<double>(devicePixelRatioF()));
    // The shift is in rows; a row SPEED draws k pixel rows tall needs a k-th of it to put its edges on
    // the same physical-pixel grid.
    const float rowShift =
        WaterfallGeometry::rowShiftFor(waterfallBottomRow, m_devicePxPerRow) / (std::max)(1.0f, plan.pixelRowsPerRow);
    m_waterfallRowShift = rowShift;

    // The sub-row scroll residual for this frame: how much of the last row advance has yet to be
    // travelled, in ring fractions. Measured against the row interval the frames are actually
    // arriving at, so it closes exactly as the next row lands.
    const double msPerRow = m_lineRateHz > 0.0 ? 1000.0 * m_framesPerRow / m_lineRateHz : 0.0;
    const double sinceRow = m_scrollClock.isValid() ? static_cast<double>(m_scrollClock.nsecsElapsed()) / 1e6 : 0.0;
    // The cap is the whole advance, so duplication's rowsPerFrame rows travel together rather than
    // being clipped to the two a single-row advance needed. The shader is told the matching slack
    // just below, and the two must move as one: a residual deeper than the slack pins every tap.
    const int scrollLagRows = (std::max)(1, m_rowsPerFrame);
    m_waterfallScrollPhase =
        WaterfallGeometry::scrollPhaseFor(m_scrollRowsAdvanced, m_waterfallHistory, sinceRow, msPerRow, scrollLagRows);
    if (m_waterfallScrollPhase == 0.0f)
        m_scrollRowsAdvanced = 0;
    // The ring advances the CEILING of what each frame owes, so it runs up to a row ahead of the
    // true position. Holding that excess back here is what makes a fractional rate travel evenly:
    // without it the picture would jump 3 rows then 2 at a 2.5-row level. Always <= 0, like the
    // residual it joins, and inside the slack tapSlackRowsFor reserves for the two together.
    if (m_waterfallHistory > 0)
        m_waterfallScrollPhase -= m_heldRows / static_cast<float>(m_waterfallHistory);

    // WHY this slack and not one row: both rowShift and the scroll residual sample below the oldest
    // visible row, and the shader's cubic kernel reaches one row further again. Keeping that slack
    // off the write head is what stops a row still being built from bleeding into the picture. It is
    // 3 while a frame is one row, as it always was, and grows with rowsPerFrame when frames are
    // duplicated, because then a single advance is that many rows deep.
    m_waterfallTapSlackRows = WaterfallGeometry::tapSlackRowsFor(m_rowsPerFrameExact);
    if (rowShift != 0.0f || m_waterfallScrollPhase != 0.0f)
        m_visibleRows = (std::min)(m_visibleRows, m_waterfallHistory - (m_waterfallTapSlackRows + 1));

    // Keep presenting while the residual closes, so the travel is drawn at the display's cadence
    // rather than only when the next row arrives. Qt: "Calling update() from within render() will
    // lead to updating continuously, throttled by vsync" (QRhiWidget::render, 6.10 docs) - so this
    // is a vsync-paced loop, not a spin, and it ends itself the moment the phase reaches zero,
    // which is what keeps an idle panadapter free.
    if (m_waterfallScrollPhase != 0.0f)
        update();

    // Logged here rather than earlier in the frame: the geometry line reports pxPerRow, which is
    // only meaningful once the visible row count for this frame has been chosen.
    if (lcSpectrumDiag().isDebugEnabled()) {
        logRenderGeometry(outputSize);
        noteRenderCadence(rowCommitted);
    }

    // Show the newest m_visibleRows rows, ending one short of the row being written.
    //
    // WHY visibleFraction has no -1: the in-flight guard lives entirely in oldestVisible, which
    // starts the window m_visibleRows back from the write head so the top pixel lands on
    // m_waterfallWriteRow - 1. Carrying a second -1 in the fraction compressed the rows into one
    // slot fewer than there are pixels, which the shader's V snap turns from a half-row drift into
    // a real defect: the top pixel resolves to writeRow - 2, the newest complete row is never
    // drawn, and one row is skipped outright.
    const int oldestVisible =
        WaterfallGeometry::oldestVisibleRow(m_waterfallWriteRow, m_visibleRows, m_waterfallHistory);
    const float scrollOffset = WaterfallGeometry::scrollOffsetFor(oldestVisible, m_waterfallHistory);
    const float visibleFraction = WaterfallGeometry::visibleFractionFor(m_visibleRows, m_waterfallHistory);

    // Use full tier bin count for waterfall (matches what updateWaterfallData writes)
    float binCount = m_waterfallTierBinCount > 0   ? static_cast<float>(m_waterfallTierBinCount)
                     : m_currentSpectrum.isEmpty() ? static_cast<float>(m_textureWidth)
                                                   : static_cast<float>(m_currentSpectrum.size());
    float tierSpanHz = m_waterfallTierSpanHz > 0 ? m_waterfallTierSpanHz : static_cast<float>(m_spanHz);
    float spanHz = static_cast<float>(m_spanHz);
    // Layout comes from RhiUtils so it cannot drift from the shaders or from the mini-pan.
    // Rows store palette positions fixed at capture (updateWaterfallData), so the shader passes them
    // through: a REF or #WBS change recolours only rows drawn after it.
    // Bins one column of the waterfall covers. Above one the shader keeps their peak instead of
    // blending the two nearest, so a one-bin carrier cannot be sampled out of the picture at a span
    // wide enough that columns are scarcer than bins.
    const float binsPerPixel =
        w > 0.0f ? binCount * qMin(1.0f, tierSpanHz > 0.0f ? spanHz / tierSpanHz : 1.0f) / w : 0.0f;

    const WaterfallGeometry::ColorUniforms color{};
    RhiUtils::WaterfallUniforms waterfallUniforms = {scrollOffset,
                                                     binCount,
                                                     static_cast<float>(m_textureWidth),
                                                     tierSpanHz,
                                                     spanHz,
                                                     visibleFraction,
                                                     static_cast<float>(m_waterfallHistory),
                                                     color.colorLow,
                                                     color.colorGain,
                                                     rowShift,
                                                     m_waterfallScrollPhase,
                                                     binsPerPixel,
                                                     static_cast<float>(m_waterfallTapSlackRows),
                                                     0.0f,
                                                     0.0f,
                                                     0.0f};
    rub->updateDynamicBuffer(m_gpu.waterfallUniformBuffer.get(), 0, sizeof(waterfallUniforms), &waterfallUniforms);

    if (!m_currentSpectrum.isEmpty()) {
        // Upload raw spectrum bins to 1D texture - GPU shader does bilinear interpolation
        int specSize = m_currentSpectrum.size();
        int offset = (m_textureWidth - specSize) / 2;

        // Reuse member vector to avoid per-frame heap allocation
        m_normalizedSpectrum.resize(m_textureWidth);
        std::fill(m_normalizedSpectrum.begin(), m_normalizedSpectrum.end(), 0.0f);
        // WHY nothing is subtracted here: this used to remove a smoothed per-frame minimum, an
        // automatic noise-floor tracker, before scaling by 0.95. It moved the trace by ~20% of the
        // chart height depending on band noise, so a signal's height depended on conditions rather
        // than on its strength, and no dBm or S-unit label could be correct. REF and SCALE define
        // the window; the radio owns them, including in auto-reference mode where it adjusts REF
        // itself and reports it. Height is now a pure function of dBm.
        for (int i = 0; i < specSize; ++i)
            m_normalizedSpectrum[offset + i] = SpectrumScale::normalizedForDb(m_currentSpectrum[i], m_minDb, m_maxDb);

        QRhiTextureSubresourceUploadDescription specDataUpload(m_normalizedSpectrum.constData(),
                                                               m_normalizedSpectrum.size() * sizeof(float));
        specDataUpload.setSourceSize(QSize(m_textureWidth, 1));
        rub->uploadTexture(m_gpu.spectrumDataTexture.get(), QRhiTextureUploadEntry(0, 0, specDataUpload));

        // Update spectrum fill uniform buffer (80 bytes, std140 layout)
        float specBinCount =
            static_cast<float>(m_currentSpectrum.isEmpty() ? m_textureWidth : m_currentSpectrum.size());
        struct {
            float fillBaseColor[4]; // offset 0: dark navy
            float fillPeakColor[4]; // offset 16: electric blue
            float glowColor[4];     // offset 32: cyan glow
            float glowIntensity;    // offset 48
            float glowWidth;        // offset 52
            float spectrumHeightPx; // offset 56
            float binCount;         // offset 60: actual bin count
            float viewportSize[2];  // offset 64
            float textureWidth;     // offset 72: for bin centering
            float spanRatio;        // offset 76: span / tier span, the waterfall's window
        } specFillUniforms = {
            {0.0f, 0.08f, 0.16f, 0.85f},        // fillBaseColor: dark navy
            {0.0f, 0.63f, 1.0f, 0.85f},         // fillPeakColor: electric blue
            {0.0f, 0.83f, 1.0f, 1.0f},          // glowColor: cyan
            0.8f,                               // glowIntensity
            0.04f,                              // glowWidth
            spectrumHeight,                     // spectrumHeight in pixels
            specBinCount,                       // binCount for shader
            {w, h},                             // viewportSize
            static_cast<float>(m_textureWidth), // textureWidth for bin centering
            // Same values the waterfall uniforms use above, so trace and waterfall window identically.
            tierSpanHz > 0.0f ? std::clamp(spanHz / tierSpanHz, 0.0f, 1.0f) : 1.0f // spanRatio
        };
        rub->updateDynamicBuffer(m_gpu.spectrumFillUniformBuffer.get(), 0, sizeof(specFillUniforms), &specFillUniforms);
    }

    // Grid lines behind the spectrum, in the spectrum area's own coordinates.
    const float dpr = static_cast<float>(devicePixelRatioF());
    int gridVertexCount = 0;
    if (m_gridEnabled && m_gpu.overlayLinePipeline) {
        rebuildGridIfNeeded(w, spectrumHeight, dpr);
        gridVertexCount =
            RhiUtils::stageOverlay(rub, m_gpu.overlayVbo.get(), m_gpu.overlayUniformBuffer.get(),
                                   m_gridVerts.constData(), m_gridVerts.size(), w, spectrumHeight, m_gridColor);
    }

    // Per-VFO overlays, staged in draw order. Each has its own buffers (see RhiUtils::stageOverlay),
    // so every write lands in this frame's batch before the pass begins.
    struct OverlayDraw {
        QRhiBuffer *vbo;
        QRhiShaderResourceBindings *srb;
        int vertexCount;
    };
    std::array<OverlayDraw, 8> overlayDraws;
    int overlayDrawCount = 0;
    auto stage = [&](QRhiBuffer *vbo, QRhiBuffer *ubo, QRhiShaderResourceBindings *srb, const float *verts,
                     int floatCount, const QColor &color) {
        const int vertexCount = RhiUtils::stageOverlay(rub, vbo, ubo, verts, floatCount, w, h, color);
        if (vertexCount > 0 && overlayDrawCount < static_cast<int>(overlayDraws.size()))
            overlayDraws[overlayDrawCount++] = {vbo, srb, vertexCount};
    };
    auto stageBar = [&](float x1, float x2, QRhiBuffer *vbo, QRhiBuffer *ubo, QRhiShaderResourceBindings *srb,
                        const QColor &color) {
        const auto verts = RhiUtils::quadVerts(x1, overlayTop, x2, spectrumHeight);
        stage(vbo, ubo, srb, verts.data(), static_cast<int>(verts.size()), color);
    };
    auto stagePassband = [&](const SpectrumGeometry::Passband &pb, QRhiBuffer *vbo, QRhiBuffer *ubo,
                             QRhiShaderResourceBindings *srb, const QColor &color) {
        const float x1 = qBound(0.0f, freqToNormalized(pb.lowHz) * w, w);
        const float x2 = qBound(0.0f, freqToNormalized(pb.highHz) * w, w);
        if (x2 > x1)
            stageBar(x1, x2, vbo, ubo, srb, color);
    };
    auto stageMarker = [&](qint64 freq, QRhiBuffer *vbo, QRhiBuffer *ubo, QRhiShaderResourceBindings *srb,
                           const QColor &color) {
        const float x = freqToNormalized(freq) * w;
        if (x >= 0 && x <= w)
            stageBar(x, x + PanadapterConstants::MarkerLineWidth, vbo, ubo, srb, color);
    };
    auto stageDashed = [&](float x, float lineWidth, QVector<float> &verts, QRhiBuffer *vbo, QRhiBuffer *ubo,
                           QRhiShaderResourceBindings *srb, const QColor &color) {
        if (x < 0 || x > w)
            return;
        verts.clear();
        DashGeometry::appendDashedVerticalLine(verts, x, lineWidth, overlayTop, spectrumHeight);
        stage(vbo, ubo, srb, verts.constData(), verts.size(), color);
    };

    if (m_gpu.overlayLinePipeline && m_gpu.overlayTrianglePipeline) {
        // Secondary VFO first, so it renders behind the primary where they overlap.
        if (m_secondaryVisible && m_secondaryFilterBw > 0 && m_secondaryTunedFreq > 0) {
            stagePassband(SpectrumGeometry::passbandFor(m_secondaryMode, m_secondaryDataSubMode, m_secondaryTunedFreq,
                                                        m_secondaryFilterBw, m_secondaryIfShift, m_rttyShift),
                          m_gpu.secondaryPassbandVbo.get(), m_gpu.secondaryPassbandUniformBuffer.get(),
                          m_gpu.secondaryPassbandSrb.get(), m_secondaryPassbandColor);
            stageMarker(SpectrumGeometry::markerFreqHz(m_secondaryTunedFreq, m_secondaryIfShift, m_secondaryMode),
                        m_gpu.secondaryMarkerVbo.get(), m_gpu.secondaryMarkerUniformBuffer.get(),
                        m_gpu.secondaryMarkerSrb.get(), m_secondaryMarkerColor);
            // The mark tone coincides with the solid marker, so only the space tone is drawn.
            if (SpectrumGeometry::isRtty(m_secondaryMode, m_secondaryDataSubMode) && m_fskMarkTone > 0)
                stageDashed(freqToNormalized(m_secondaryTunedFreq - m_rttyShift) * w,
                            PanadapterConstants::RttyDashLineWidth, m_secRttyDashVerts, m_gpu.secRttySpaceVbo.get(),
                            m_gpu.secRttySpaceUniformBuffer.get(), m_gpu.secRttySpaceSrb.get(),
                            m_secondaryRttyToneColor);
        }

        if (m_cursorVisible && m_filterBw > 0 && m_tunedFreq > 0) {
            // K4 IF shift is in decahertz: the passband centre's offset from the dial.
            stagePassband(
                SpectrumGeometry::passbandFor(m_mode, m_dataSubMode, m_tunedFreq, m_filterBw, m_ifShift, m_rttyShift),
                m_gpu.passbandVbo.get(), m_gpu.passbandUniformBuffer.get(), m_gpu.passbandSrb.get(), m_passbandColor);

            // FSK-D and AFSK-A: the dial is the mark, which the marker already shows; space is one
            // shift below.
            if (SpectrumGeometry::isRtty(m_mode, m_dataSubMode) && m_fskMarkTone > 0)
                stageDashed(freqToNormalized(m_tunedFreq - m_rttyShift) * w, PanadapterConstants::RttyDashLineWidth,
                            m_rttyDashVerts, m_gpu.rttySpaceVbo.get(), m_gpu.rttySpaceUniformBuffer.get(),
                            m_gpu.rttySpaceSrb.get(), m_rttyToneColor);

            // CW: marker at the passband centre (dial + IS); other modes: at the dial.
            stageMarker(SpectrumGeometry::markerFreqHz(m_tunedFreq, m_ifShift, m_mode), m_gpu.markerVbo.get(),
                        m_gpu.markerUniformBuffer.get(), m_gpu.markerSrb.get(), m_frequencyMarkerColor);

            // TX marker when RIT/XIT moves TX away from RX. m_txFreq is the TX dial, so CW gets the
            // same pitch offset as the RX marker.
            if (m_txMarkerVisible && m_txFreq > 0 && m_spanHz > 0) {
                qint64 txDisplayFreq = m_txFreq;
                if (m_mode == SpectrumGeometry::Mode::Cw)
                    txDisplayFreq += m_cwPitch;
                else if (m_mode == SpectrumGeometry::Mode::CwR)
                    txDisplayFreq -= m_cwPitch;
                stageMarker(txDisplayFreq, m_gpu.txMarkerVbo.get(), m_gpu.txMarkerUniformBuffer.get(),
                            m_gpu.txMarkerSrb.get(), m_txMarkerColor);
            }

            // Notch: NM is an audio offset from the dial (SpectrumGeometry::notchFreqHz, shared with
            // the mini-pan).
            if (m_notchEnabled && m_notchPitchHz > 0 && m_spanHz > 0) {
                const float notchX =
                    freqToNormalized(SpectrumGeometry::notchFreqHz(m_mode, m_tunedFreq, m_notchPitchHz)) * w;
                stageDashed(notchX, PanadapterConstants::MarkerLineWidth, m_notchDashVerts, m_gpu.notchVbo.get(),
                            m_gpu.notchUniformBuffer.get(), m_gpu.notchSrb.get(), m_notchColor);
            }
        }
    }

    cb->resourceUpdate(rub);

    // Begin render pass (clear color = the spectrum background; see K4Styles::Colors)
    cb->beginPass(renderTarget(), QColor(K4Styles::Colors::SpectrumBackground), {1.0f, 0}, nullptr);

    // At #WFH0 or #WFH100 one area has no height. Its draws are skipped (a zero-height viewport is
    // invalid on Vulkan); waterfall rows are still recorded above, so the history is there when the
    // area returns.
    const bool waterfallShown = waterfallHeight >= 1.0f;
    const bool spectrumShown = spectrumHeight >= 1.0f;

    // Draw waterfall (bottom portion)
    if (waterfallShown && m_gpu.waterfallPipeline) {
        cb->setViewport({0, 0, w, waterfallHeight});
        cb->setGraphicsPipeline(m_gpu.waterfallPipeline.get());
        cb->setShaderResources(m_gpu.waterfallSrb.get());
        const QRhiCommandBuffer::VertexInput waterfallVbufBinding(m_gpu.waterfallVbo.get(), 0);
        cb->setVertexInput(0, 1, &waterfallVbufBinding);
        cb->draw(6);
    }

    // Draw grid BEHIND spectrum (in spectrum area)
    if (spectrumShown && gridVertexCount > 0) {
        cb->setViewport({0, waterfallHeight, w, spectrumHeight});
        cb->setGraphicsPipeline(m_gpu.overlayLinePipeline.get());
        cb->setShaderResources(m_gpu.overlaySrb.get());
        const QRhiCommandBuffer::VertexInput gridVbufBinding(m_gpu.overlayVbo.get(), 0);
        cb->setVertexInput(0, 1, &gridVbufBinding);
        cb->draw(gridVertexCount);
    }

    // Draw spectrum fill ON TOP of grid (shader-based fullscreen quad)
    if (spectrumShown && !m_currentSpectrum.isEmpty() && m_gpu.spectrumFillPipeline) {
        cb->setViewport({0, waterfallHeight, w, spectrumHeight});
        cb->setGraphicsPipeline(m_gpu.spectrumFillPipeline.get());
        cb->setShaderResources(m_gpu.spectrumFillSrb.get());

        const QRhiCommandBuffer::VertexInput quadVbufBinding(m_gpu.fullscreenQuadVbo.get(), 0);
        cb->setVertexInput(0, 1, &quadVbufBinding);
        cb->draw(6); // Fullscreen quad (2 triangles)
    }

    // Draw overlays (full viewport for markers and passbands)
    cb->setViewport({0, 0, w, h});
    for (int i = 0; spectrumShown && i < overlayDrawCount; ++i) {
        const OverlayDraw &draw = overlayDraws[i];
        cb->setGraphicsPipeline(m_gpu.overlayTrianglePipeline.get());
        cb->setShaderResources(draw.srb);
        const QRhiCommandBuffer::VertexInput vbufBinding(draw.vbo, 0);
        cb->setVertexInput(0, 1, &vbufBinding);
        cb->draw(draw.vertexCount);
    }

    cb->endPass();
}

void PanadapterRhiWidget::rebuildGridIfNeeded(float w, float spectrumHeight, float dpr) {
    if (w == m_gridWidth && spectrumHeight == m_gridHeight && dpr == m_gridDpr)
        return;
    m_gridWidth = w;
    m_gridHeight = spectrumHeight;
    m_gridDpr = dpr;
    m_gridVerts.clear();

    // WHY: Fixed-pixel grid cells. The grid is a visual reference (graph-paper), decoupled from
    // both the frequency labels (which snap to round dial values) and the dB/S-meter scale.
    // Cells keep a constant VISIBLE size: spacing is a logical px constant scaled by the device
    // pixel ratio, so the number of cells changes with window size / spectrum-waterfall ratio
    // while each cell stays the same size. The trailing partial cell at the top/right is normal.
    const float cellW = PanadapterConstants::GridCellWidthPx * dpr;
    const float cellH = PanadapterConstants::GridCellHeightPx * dpr;

    // Horizontal lines every cellH up the spectrum area
    if (cellH > 0.0f)
        for (float y = cellH; y < spectrumHeight; y += cellH)
            m_gridVerts << 0.0f << y << w << y;

    // Vertical lines every cellW across the width
    if (cellW > 0.0f)
        for (float x = cellW; x < w; x += cellW)
            m_gridVerts << x << 0.0f << x << spectrumHeight;
}

void PanadapterRhiWidget::updateSpectrum(const QByteArray &payload, int binsOffset, int binCount, qint64 centerFreq,
                                         qint32 sampleRate, float noiseFloor) {
    // WHY validated here: binCount is read off the wire, and every bin is written into a texture row
    // centred at (m_textureWidth - binCount) / 2. A count wider than the row made that offset
    // negative and wrote outside m_waterfallData and m_normalizedSpectrum.
    if (SpectrumGeometry::usableBinCount(payload.size(), binsOffset, binCount, m_textureWidth) == 0) {
        // Logged on the 1st, 2nd, 4th, 8th... drop so a stream of bad frames cannot flood the log.
        static quint64 dropped = 0;
        ++dropped;
        if ((dropped & (dropped - 1)) == 0)
            qCWarning(lcSpectrumRender) << "Dropped PAN frame:" << binCount << "bins at offset" << binsOffset << "in a"
                                        << payload.size() << "byte payload, texture width" << m_textureWidth << "("
                                        << dropped << "dropped so far)";
        return;
    }

    m_centerFreq = centerFreq;
    m_noiseFloor = noiseFloor;

    // Zero-copy view into payload's bin data
    QByteArray bins = QByteArray::fromRawData(payload.constData() + binsOffset, binCount);

    // K4 tier span = sampleRate * 1000 Hz
    qint32 tierSpanHz = sampleRate * 1000;
    int totalBins = binCount;

    // === Full-tier path (all bins → waterfall storage) ===
    decompressBins(bins, m_tierRawSpectrum);

    // Reset tier EMA on tier transition to avoid cross-tier blending
    if (sampleRate != m_lastTierSampleRate) {
        if (lcSpectrumDiag().isDebugEnabled())
            logTierCrossing(m_lastTierSampleRate, sampleRate, tierSpanHz);

        // WHY the waterfall is discarded here: stored rows hold raw bins whose width is the tier
        // they were captured at, but the shader windows every row with a single tierSpanHz. Rows
        // from the previous tier would be redrawn at the new tier's scale, silently moving every
        // signal in the history sideways. Clearing costs the visible history (~40 s at 12 fps) and
        // is only paid when the radio actually changes tier, which is rarer than changing span.
        // The alternative, keeping the rows and windowing each by its own tier, is truthful but
        // leaves the older rows covering less than the display width — rejected as a look-and-feel
        // call, not a correctness one.
        if (m_lastTierSampleRate > 0) {
            m_framesInRow = 0;
            m_waterfallData.fill(0);
            m_rowTierSpanHz.fill(0.0f);
            m_waterfallNeedsFullClear = true;
        }

        m_tierAverager.reset(); // no averaging across a tier change
        m_lastTierSampleRate = sampleRate;
    }
    m_tierAverager.add(m_tierRawSpectrum, m_tierSpectrum); // #AVG (PowerAverager)
    m_waterfallTierBinCount = totalBins;
    m_waterfallTierSpanHz = static_cast<float>(tierSpanHz);

    // === Trace: the same full-tier bins as the waterfall ===
    // WHY not a crop of the visible bins: the trace used to take floor(span/tier × bins) bins from
    // floor((bins - n) / 2) and stretch them over the width, drawing bin i at the left edge of its
    // slot. The waterfall windows the full tier continuously and draws bin i at its centre, so the
    // trace sat half a bin or more left of the waterfall (SPEC-011). spectrum_fill.frag now applies
    // the waterfall's window math to the same bins.
    // #AVG over the last n frames, in power (PowerAverager). A tier change alters the bin count and
    // restarts the average, so nothing from the old resolution is blended in.
    m_traceAverager.addEased(m_tierRawSpectrum, m_currentSpectrum);

    // The radio reports the noise floor it measured, in the same dBm the bins are meant to be in
    // once RhiUtils::K4_DBM_OFFSET is applied. Comparing the two is a free check that the offset is
    // right — a systematic gap means every dBm and S-unit on the scale is off by that much. Logged
    // only when the disagreement changes, so it stays quiet while the calibration holds.
    if (lcSpectrumDiag().isDebugEnabled() && !m_tierRawSpectrum.isEmpty()) {
        // Raw bins, not the averaged trace: averaging changes the noise statistics and would be read
        // as a calibration error. The median is the meaningful
        // comparison — with signals sparse across the span, most bins are noise, whereas the single
        // lowest bin is the deepest downward excursion of that noise and sits well below any floor
        // statistic the radio would report.
        QVector<float> sorted = m_tierRawSpectrum;
        std::sort(sorted.begin(), sorted.end());
        const float medianDbm = sorted[sorted.size() / 2];
        // 5th percentile, not the outright minimum: the lowest single bin is the deepest downward
        // excursion of the noise and moves several dB frame to frame, which made this line fire
        // over a thousand times in one session. A low percentile tracks the same floor without the
        // jitter.
        const float minDbm = sorted[sorted.size() / 20];
        // A sanity check, not the calibration (that came from a carrier against SMH; see
        // SpectrumScale::K4_DBM_OFFSET). With the offset right, noise statistics put this percentile
        // some dB below the radio's floor and the median ~3-4 dB above it; a shift of ~16 dB is
        // what the old 146 looked like. Logged on settling and on a sustained change.
        // Smoothed before comparing: calibration error is a standing offset, so only a sustained
        // move is worth a line. Per-frame variation is band noise, not the constant drifting.
        const float delta = minDbm - m_noiseFloor;
        m_calibDelta = (m_calibSamples == 0) ? delta : 0.02f * delta + 0.98f * m_calibDelta;
        ++m_calibSamples;

        // One line once the average has settled, then only on a sustained change. Reporting the
        // settled value even when it is small is the point: a silent check cannot be told apart
        // from a broken one, and "offset +0.6 dB" is the evidence that the constant is right.
        const bool settled = m_calibSamples == 120;
        const bool drifted = m_calibLogged && std::abs(m_calibDelta - m_lastLoggedCalibDelta) >= 2.0f;
        if (settled || drifted) {
            m_calibLogged = true;
            m_lastLoggedCalibDelta = m_calibDelta;
            qCDebug(
                lcSpectrumDiag, "%s",
                qPrintable(QString::asprintf("CALIB       radio floor %.1f dBm  raw min %.1f  raw median %.1f  "
                                             "smoothed offset %+.1f dB  (K4_DBM_OFFSET %.0f)",
                                             m_noiseFloor, minDbm, medianDbm, m_calibDelta, RhiUtils::K4_DBM_OFFSET)));
        }
    }

    // A row is written per render, not per frame: a frame arriving before the previous one was
    // drawn replaces it (the EMA has already folded it in), and that history slice is never stored.
    if (m_waterfallNeedsUpdate && lcSpectrumDiag().isDebugEnabled())
        ++m_cadenceCoalesced;
    m_waterfallNeedsUpdate = true;
    updateFreqScaleOverlay(); // Update frequency labels when center freq changes
    update();
}

void PanadapterRhiWidget::decompressBins(const QByteArray &bins, QVector<float> &out) {
    // K4 spectrum bins: dBm = raw_byte - RhiUtils::K4_DBM_OFFSET
    out.resize(bins.size());
    for (int i = 0; i < bins.size(); ++i) {
        out[i] = static_cast<quint8>(bins[i]) - RhiUtils::K4_DBM_OFFSET;
    }
}

void PanadapterRhiWidget::updateWaterfallData() {
    // Use full-tier data for waterfall (eliminates black bars on span change)
    const QVector<float> &source = m_tierSpectrum.isEmpty() ? m_currentSpectrum : m_tierSpectrum;
    if (source.isEmpty())
        return;

    // Upload raw bins centered in texture for shader sampling
    int row = m_waterfallWriteRow;
    int specSize = source.size();
    int offset = (m_textureWidth - specSize) / 2;

    // The first frame of a row replaces what the slot held; later ones (SPEED slower than Fill)
    // fold in by peak below.
    // A frame of a different width cannot fold into the row (its bins would meet bytes another frame
    // never wrote): the row starts again from it.
    const bool folding = m_framesInRow > 0 && specSize == m_rowSpecSize;
    if (!folding)
        m_framesInRow = 0;
    m_rowSpecSize = specSize;
    if (!folding) // clear row (zeros outside bin region = no signal)
        std::memset(&m_waterfallData[static_cast<qsizetype>(row) * m_textureWidth], 0, m_textureWidth);

    // Record which tier this row holds. The renderer applies one tierSpanHz to every row, so this
    // is what makes it measurable how many on-screen rows are being windowed at the wrong scale.
    if (row >= 0 && row < m_rowTierSpanHz.size())
        m_rowTierSpanHz[row] = m_waterfallTierSpanHz;

    // Palette positions fixed at capture under the current colour window (REF, #WBS): the row keeps
    // its colour as the history scrolls, as on the K4. A live window recoloured the whole waterfall
    // on every ~1 dB AutoRef step, which read as a flicker over the history.
    const WaterfallGeometry::ColorWindow window =
        WaterfallGeometry::colorWindowFor(static_cast<float>(m_refLevel), m_scale, m_waterfallColorRange);
    quint8 *dst = m_waterfallData.data() + static_cast<qsizetype>(row) * m_textureWidth + offset;
    for (int i = 0; i < specSize; ++i) {
        const quint8 byte = WaterfallGeometry::capturedByteFor(source[i], window);
        if (folding)
            WaterfallGeometry::foldPeak(dst + i, &byte, 1);
        else
            dst[i] = byte;
    }
}

bool PanadapterRhiWidget::duplicateFramesForSpeed() {
    // PROTOTYPE ONLY. Duplication is the default so the branch exercises it; QK4_WATERFALL_DUPLICATE=0
    // restores the magnified rows this branch is being compared against, which lets the two be
    // judged on the same band minutes apart instead of across a rebuild. Read once: the mechanism
    // must not change under a running waterfall, because the rows already stored were written for
    // one of them.
    static const bool duplicate =
        qEnvironmentVariable("QK4_WATERFALL_DUPLICATE", QStringLiteral("1")) != QStringLiteral("0");
    return duplicate;
}

void PanadapterRhiWidget::uploadWaterfallRows(QRhiResourceUpdateBatch *rub, int firstRow, int count) {
    if (!rub || count <= 0 || !m_gpu.waterfallTexture || m_textureWidth <= 0)
        return;
    // Rows are contiguous in the ring and in the texture, so a run of them is one upload. One byte
    // per texel (the row holds palette positions), so the byte count is width x rows.
    QRhiTextureSubresourceUploadDescription upload(m_waterfallData.constData() +
                                                       static_cast<qsizetype>(firstRow) * m_textureWidth,
                                                   static_cast<int>(static_cast<qsizetype>(m_textureWidth) * count));
    upload.setDestinationTopLeft(QPoint(0, firstRow));
    upload.setSourceSize(QSize(m_textureWidth, count));
    rub->uploadTexture(m_gpu.waterfallTexture.get(), QRhiTextureUploadEntry(0, 0, upload));
}

void PanadapterRhiWidget::noteLineCommitted() {
    // WHY measured and smoothed: the K4 grants up to the #FPS asked for, and arrival jitters. A gap
    // over a second is a pause (transmitting, a stall), not the rate.
    if (m_lineClock.isValid()) {
        const qint64 ns = m_lineClock.nsecsElapsed();
        if (ns > 5'000'000 && ns < 1'000'000'000) {
            const double hz = 1e9 / static_cast<double>(ns);
            m_lineRateHz = m_lineSamples == 0 ? hz : m_lineRateHz + 0.1 * (hz - m_lineRateHz);
            ++m_lineSamples;
        }
    }
    m_lineClock.restart();
}

void PanadapterRhiWidget::setWaterfallSpeedLevel(int level) {
    const int clamped = WaterfallGeometry::clampSpeedLevel(level);
    if (m_waterfallSpeedLevel != clamped) {
        m_waterfallSpeedLevel = clamped;
        update();
    }
}

int PanadapterRhiWidget::speedLevelAfter(int level, int delta) const {
    // Before the first frame there is no row count to judge against; the clamp alone then applies,
    // and the next frame's geometry will withdraw anything that does not fit.
    const int rows = m_pixelRows > 0 ? m_pixelRows : MIN_VISIBLE_ROWS;
    return WaterfallGeometry::stepSpeedLevel(level, delta, rows, MIN_VISIBLE_ROWS, devicePixelRatioF(),
                                             m_framebufferPerPanel);
}

void PanadapterRhiWidget::logTierCrossing(qint32 oldSampleRate, qint32 newSampleRate, qint32 newTierSpanHz) {
    // The first packet after construction or reset moves the tier from 0, which is initialization
    // rather than a crossing: there is no history to rescale and no meaningful ratio. Logging it
    // would put two misleading "rescaleFactor 0x" lines in front of every real measurement.
    if (oldSampleRate <= 0)
        return;

    const float oldTierSpanHz = static_cast<float>(oldSampleRate) * 1000.0f;

    // How many rows already on screen were captured at a tier other than the one about to become
    // current. Those rows keep their old bins but get windowed with the new tier span, so this is
    // the count of rows the next frame will draw at the wrong frequency scale.
    int staleRows = 0;
    for (float rowSpan : std::as_const(m_rowTierSpanHz)) {
        if (rowSpan > 0.0f && !qFuzzyCompare(rowSpan, static_cast<float>(newTierSpanHz)))
            ++staleRows;
    }

    const float spanRatioBefore =
        oldTierSpanHz > 0.0f ? qMin(1.0f, static_cast<float>(m_spanHz) / oldTierSpanHz) : 0.0f;
    const float spanRatioAfter = newTierSpanHz > 0 ? qMin(1.0f, static_cast<float>(m_spanHz) / newTierSpanHz) : 0.0f;
    const float rescaleFactor = oldTierSpanHz > 0.0f ? static_cast<float>(newTierSpanHz) / oldTierSpanHz : 0.0f;

    qCDebug(lcSpectrumDiag).nospace() << "TIER CROSS  sampleRate " << oldSampleRate << "->" << newSampleRate
                                      << " kHz  tierSpan " << static_cast<qint32>(oldTierSpanHz) << "->"
                                      << newTierSpanHz << " Hz  rescaleFactor " << rescaleFactor << "x  span "
                                      << m_spanHz << " Hz  spanRatio " << spanRatioBefore << "->" << spanRatioAfter
                                      << "  writeRow " << m_waterfallWriteRow << "  staleRows " << staleRows << "/"
                                      << m_waterfallHistory
                                      << "  (EMA reset this frame: trace may flash independently)";
}

void PanadapterRhiWidget::logRenderGeometry(const QSize &outputSize) {
    if (outputSize.isEmpty())
        return;

    // The first size is settled before any PAN packet arrives, so a size-change-only trigger would
    // report the horizontal figures as zero and never revisit them. Allow exactly one repeat once
    // bin data exists, so pxPerBin is answered without logging every frame.
    // The split ratio is draggable (0.1..0.9), and it scales the waterfall's share of the height,
    // so it moves pxPerRow further than resizing the window does. Treat a ratio change as a
    // geometry change or the most direct control over the artifact would go unrecorded.
    const bool haveBins = m_waterfallTierSpanHz > 0.0f && m_waterfallTierBinCount > 0;
    // WHY the row count and row height are watched too: the SPEED plan can change them with the
    // output size, the split and the row shift all unmoved, and that is precisely the event worth
    // catching - it is what moves the whole waterfall up the screen or back down. Leaving them out
    // meant the one thing being hunted printed nothing (2026-11-25).
    const bool sameGeometry = outputSize == m_lastLoggedOutputSize &&
                              qFuzzyCompare(m_spectrumRatio, m_lastLoggedSpectrumRatio) &&
                              m_waterfallRowShift == m_lastLoggedRowShift && m_visibleRows == m_lastLoggedVisibleRows &&
                              m_pixelRowsPerRow == m_lastLoggedPixelRowsPerRow;
    if (sameGeometry && (m_geometryLoggedWithBins || !haveBins))
        return;
    m_lastLoggedOutputSize = outputSize;
    m_lastLoggedSpectrumRatio = m_spectrumRatio;
    m_lastLoggedRowShift = m_waterfallRowShift;
    m_lastLoggedVisibleRows = m_visibleRows;
    m_lastLoggedPixelRowsPerRow = m_pixelRowsPerRow;
    m_geometryLoggedWithBins = haveBins;

    // The SAME value render() uses, derived as the remainder of the split rather than truncated a
    // second time from the ratio: the two expressions differ by a pixel for most window heights, and
    // a diagnostic that disagrees with the renderer by a pixel is worse than none.
    const float spectrumHeightPx = std::floor(static_cast<float>(outputSize.height()) * m_spectrumRatio);
    const float waterfallHeightPx = static_cast<float>(outputSize.height()) - spectrumHeightPx;
    const float pxPerRow = m_visibleRows > 0 ? waterfallHeightPx / m_visibleRows : 0.0f;

    // Rows follow PANEL pixels, so pxPerRow is ~framebufferPerPanel and the ratio below is 1:1
    // against the panel, not against the framebuffer. Judging it against the old whole-number
    // devicePxPerRow reported "1:1 physical" in a fractional scaled mode where it was really 0.64 of
    // a panel pixel per row - the one case where the verdict mattered most.
    // Judged against what the current step ASKED for, not against one panel pixel: at SPEED 1/5 on
    // a 2x panel a row is meant to be ten framebuffer pixels tall, and calling that "blur
    // returning" reported the setting working as a fault.
    const float wantedPxPerRow = static_cast<float>(m_framebufferPerPanel > 0.0 ? m_framebufferPerPanel : 1.0) *
                                 (std::max)(1.0f, m_pixelRowsPerRow);
    const float perPhysical = wantedPxPerRow > 0.0f ? pxPerRow / wantedPxPerRow : pxPerRow;
    const char *verdict = perPhysical <= 1.05f ? "as asked"
                          : perPhysical < 2.0f ? "above it, clamped by stored rows"
                                               : "well above it, blur returning";

    // What limits how smoothly the picture moves at this step. The sub-row scroll spreads each row
    // advance across the display's refreshes, so drawing is no longer the constraint - but it cannot
    // add detail between moments the radio never sent. Past about two physical pixels per arriving
    // row, more frames is the only thing that helps, and Display FPS in the MENU is where the
    // operator raises it (QK4 never writes #FPS unasked).
    // Seconds of history on screen: a debug number only. The SPEED key shows a bare level, because
    // this one moves with the window height, the #WFH split and the measured frame rate.
    const double secondsOnScreen = WaterfallGeometry::secondsOnScreen(
        m_visibleRows, m_waterfallSpeedLevel, m_lineRateHz, devicePixelRatioF(), m_framebufferPerPanel);

    // Judged on the travel ONE FRAME buys, not on how tall a row is drawn: under duplication rows
    // stay one panel pixel at every step, so testing the drawn height would call the fastest step
    // frame-paced and report nothing.
    const float pxPerFrame = (std::max)(1.0f, m_pixelRowsPerRow) * (std::max)(1.0f, m_rowsPerFrameExact);
    const char *smoothness =
        pxPerFrame <= 2.0f ? "frame-paced" : "frame-limited (raise Display FPS in the MENU for a smoother fast step)";

    const float visibleBins = m_waterfallTierSpanHz > 0.0f
                                  ? static_cast<float>(m_waterfallTierBinCount) *
                                        qMin(1.0f, static_cast<float>(m_spanHz) / m_waterfallTierSpanHz)
                                  : 0.0f;
    const float pxPerBin = visibleBins > 0.0f ? static_cast<float>(outputSize.width()) / visibleBins : 0.0f;

    // WHY a formatted string and not a chain of <<: a long operator<< chain sitting near the
    // column limit is wrapped differently by different clang-format 18 builds, so CI's apt binary
    // rejected what the Homebrew one accepted. One asprintf has no wrapping decision to disagree
    // about, and reads better besides.
    qCDebug(lcSpectrumDiag, "%s",
            qPrintable(QString::asprintf(
                "GEOMETRY    output %dx%d px  dpr %g  framebuffer/panel %.3f  "
                "devicePxPerRow %d  rowShift %g  spectrumRatio %g  "
                "waterfall %.1f px  rows %d/%d visible/stored  "
                "pxPerRow %.4f (%s)  visibleBins %.0f  pxPerBin %.2f  "
                "SPEED level %d (%.1f s on screen)  lineRate %.2f Hz measured  "
                "pixelRowsPerRow %.2f  framesPerRow %d  rowsPerFrame %.3f  held %.2f  "
                "tapSlack %d  scrollPhase %g  smoothness %s",
                outputSize.width(), outputSize.height(), devicePixelRatioF(), m_framebufferPerPanel, m_devicePxPerRow,
                m_waterfallRowShift, m_spectrumRatio, waterfallHeightPx, m_visibleRows, m_waterfallHistory, pxPerRow,
                verdict, visibleBins, pxPerBin, m_waterfallSpeedLevel, secondsOnScreen, m_lineRateHz, m_pixelRowsPerRow,
                m_framesPerRow, double(m_rowsPerFrameExact), double(m_heldRows), m_waterfallTapSlackRows,
                m_waterfallScrollPhase, smoothness)));
}

void PanadapterRhiWidget::updateDevicePxPerRow() {
    const QScreen *current = screen();
    const QRect geometry = current ? current->geometry() : QRect();
    const qreal dpr = devicePixelRatioF();
    if (current == m_panelScaleScreen && geometry == m_panelScaleGeometry && qFuzzyCompare(dpr, m_panelScaleDpr))
        return;
    m_panelScaleScreen = current;
    m_panelScaleGeometry = geometry;
    m_panelScaleDpr = dpr;
    m_framebufferPerPanel = PanelScale::framebufferPixelsPerPanelPixel(current);
    m_devicePxPerRow = WaterfallGeometry::devicePxPerRowFor(m_framebufferPerPanel);
}

void PanadapterRhiWidget::noteRenderCadence(bool rowCommitted) {
    if (!m_cadenceClock.isValid())
        m_cadenceClock.start();
    ++m_cadenceRenders;
    if (!rowCommitted)
        return;

    const qint64 now = m_cadenceClock.nsecsElapsed();
    if (m_cadenceLastRowNs >= 0) {
        const qint64 interval = now - m_cadenceLastRowNs;
        const qreal refreshHz = screen() ? screen()->refreshRate() : 60.0;
        const qint64 refreshNs = static_cast<qint64>(1e9 / (refreshHz > 0.0 ? refreshHz : 60.0));
        const int refreshes =
            static_cast<int>(std::clamp((interval + refreshNs / 2) / refreshNs, qint64{0}, qint64{7}));
        ++m_cadenceRefreshesPerRow[static_cast<size_t>(refreshes)];
        m_cadenceMinRowNs = m_cadenceRows == 0 ? interval : (std::min)(m_cadenceMinRowNs, interval);
        m_cadenceMaxRowNs = (std::max)(m_cadenceMaxRowNs, interval);
        m_cadenceSumRowNs += interval;
        ++m_cadenceRows;
    }
    m_cadenceLastRowNs = now;

    if (m_cadenceRows < CadenceReportRows)
        return;
    const auto &h = m_cadenceRefreshesPerRow;
    qCDebug(
        lcSpectrumDiag, "%s",
        qPrintable(QString::asprintf("CADENCE     rows %d  row interval ms mean %.1f min %.1f max %.1f  "
                                     "refreshes/row 1:%d 2:%d 3:%d 4:%d 5:%d 6:%d 7+:%d (0:%d)  "
                                     "renders/row %.2f  frames coalesced %d",
                                     m_cadenceRows, m_cadenceSumRowNs / 1e6 / m_cadenceRows, m_cadenceMinRowNs / 1e6,
                                     m_cadenceMaxRowNs / 1e6, h[1], h[2], h[3], h[4], h[5], h[6], h[7], h[0],
                                     static_cast<double>(m_cadenceRenders) / m_cadenceRows, m_cadenceCoalesced)));
    m_cadenceRows = 0;
    m_cadenceRenders = 0;
    m_cadenceCoalesced = 0;
    m_cadenceSumRowNs = 0;
    m_cadenceMaxRowNs = 0;
    m_cadenceRefreshesPerRow.fill(0);
}

qint64 PanadapterRhiWidget::displayCenterHz() const {
    // In CW the display centre is offset by the IF shift to match the K4's display convention: the
    // VFO marker (at dial + IS*10) appears centred, and labels show dial-equivalent frequencies so
    // CW operators can read tuning positions directly from the waterfall. The K4 auto-adjusts IS
    // to track CW pitch, keeping the display in sync.
    return SpectrumGeometry::displayCenterHz(m_centerFreq, m_ifShift, m_mode);
}

float PanadapterRhiWidget::freqToNormalized(qint64 freq) const {
    // Map frequency to normalized range [0.0, 1.0] for drawing markers and passbands.
    return SpectrumGeometry::normalizedXFor(freq, displayCenterHz(), m_spanHz);
}

qint64 PanadapterRhiWidget::xToFreq(int x, int w) const {
    // Map pixel position to frequency for click-to-tune, in the same shifted coordinate system as
    // the display so the click lands where the user sees it on the frequency labels.
    if (w <= 0)
        return m_centerFreq;
    // Clamp to [0, 1] to prevent runaway acceleration when dragging past edges
    const double normalized = std::clamp(static_cast<double>(x) / static_cast<double>(w), 0.0, 1.0);
    return SpectrumGeometry::freqForNormalizedX(normalized, displayCenterHz(), m_spanHz);
}

int PanadapterRhiWidget::calculateGridInterval(int spanHz) const {
    int targetLines = 10;
    static const int niceIntervals[] = {
        100, 200, 500, 1000, 2000, 5000, 10000, 20000, 50000, 100000,
    };
    for (int nice : niceIntervals) {
        if (spanHz / nice <= targetLines + 2)
            return nice;
    }
    return 100000;
}

// Configuration setters
void PanadapterRhiWidget::setWaterfallHeight(int percent) {
    // The waterfall's share of the panadapter, as the K4 draws it: the whole 0-100 % range
    // ("#WFHnnn; where nnn is 000 to 100 percent", Programmer's Reference D12), so 0 is spectrum only
    // and 100 waterfall only. QK4 once stopped at 10-90.
    const int clamped =
        std::clamp(percent, SpectrumDisplayLimits::WaterfallHeightMin, SpectrumDisplayLimits::WaterfallHeightMax);
    m_spectrumRatio = static_cast<float>(SpectrumDisplayLimits::WaterfallHeightMax - clamped) /
                      static_cast<float>(SpectrumDisplayLimits::WaterfallHeightMax);
    updateDbmScaleOverlay();  // Resize dBm scale to match new spectrum area
    updateFreqScaleOverlay(); // Reposition frequency labels at boundary
    update();
}

void PanadapterRhiWidget::setTunedFrequency(qint64 freq) {
    if (m_tunedFreq != freq) {
        m_tunedFreq = freq;
        update();
    }
}

void PanadapterRhiWidget::setFilterBandwidth(int bwHz) {
    m_filterBw = bwHz;
    update();
}

void PanadapterRhiWidget::setMode(const QString &mode) {
    m_mode = SpectrumGeometry::modeFromString(mode);
    updateFreqScaleOverlay();
    update();
}

void PanadapterRhiWidget::setDataSubMode(int subMode) {
    const SpectrumGeometry::DataSubMode parsed = SpectrumGeometry::dataSubModeFromInt(subMode);
    if (m_dataSubMode != parsed) {
        m_dataSubMode = parsed;
        update();
    }
}

void PanadapterRhiWidget::setIfShift(int shift) {
    if (m_ifShift != shift) {
        m_ifShift = shift;
        updateFreqScaleOverlay();
        update();
    }
}

void PanadapterRhiWidget::setCwPitch(int pitchHz) {
    if (m_cwPitch != pitchHz) {
        m_cwPitch = pitchHz;
        update();
    }
}

void PanadapterRhiWidget::clear() {
    // Clear runtime data buffers, including the full-tier EMA so the first frame after a reconnect
    // is not blended with the last one before it.
    m_currentSpectrum.clear();
    m_averagingLevel = -1; // the next session's #AVG always applies
    m_tierAverager.reset();
    m_traceAverager.reset();
    m_tierSpectrum.clear();
    m_tierRawSpectrum.clear();
    m_lastTierSampleRate = 0;
    m_waterfallTierBinCount = 0;
    m_waterfallTierSpanHz = 0;
    m_waterfallWriteRow = 0;
    m_framesInRow = 0;
    m_lineClock.invalidate(); // the first commit after a reconnect is not an interval
    m_lineSamples = 0;
    m_lineRateHz = 0.0;
    m_pixelRowsPerRow = 1.0f;
    m_pixelRows = 0;
    m_scrollRowsAdvanced = 0;
    // One row per frame until the next render's plan says otherwise: the commit path runs before the
    // plan is applied, so a stale duplication count would write the first frame of the new session
    // into the old level's number of rows.
    m_rowsPerFrame = 1;
    m_rowsPerFrameExact = 1.0f;
    m_heldRows = 0.0f;
    m_waterfallTapSlackRows = WaterfallGeometry::tapSlackRowsFor(1.0f);
    m_waterfallScrollPhase = 0.0f;
    m_scrollClock.invalidate();
    m_waterfallData.fill(0);
    m_rowTierSpanHz.fill(0.0f);
    m_waterfallNeedsFullClear = true;

    // Reset all radio state to header defaults.
    // Most values match their member initializers; only m_cursorVisible differs
    // (header inits to true, clear() hides it on disconnect).
    m_centerFreq = 0;
    m_tunedFreq = 0;
    m_spanHz = 10000;
    m_mode = SpectrumGeometry::Mode::Usb;
    m_dataSubMode = SpectrumGeometry::DataSubMode::DataA;
    m_noiseFloor = -130.0f;
    m_cwPitch = SpectrumGeometry::DefaultCwPitchHz;
    m_ifShift = 50;
    m_filterBw = 2400;
    m_notchEnabled = false;
    m_notchPitchHz = 0;
    m_cursorVisible = false; // Intentionally differs from header default (true)
    m_secondaryTunedFreq = 0;
    m_secondaryFilterBw = 0;
    m_secondaryMode = SpectrumGeometry::Mode::Unknown;
    m_secondaryDataSubMode = SpectrumGeometry::DataSubMode::DataA;
    m_secondaryIfShift = 50;
    m_txFreq = 0;
    m_txMarkerVisible = false;
    m_fskMarkTone = 915;
    m_rttyShift = 170;

    // The next session's #REF / #SCL set the window again; until then show the default, not the
    // last radio's. The split (m_spectrumRatio) is kept: it is layout, and #WFH replaces it.
    m_refLevel = SpectrumDisplayLimits::RefLevelDefault;
    m_scale = SpectrumDisplayLimits::ScaleDefault;
    m_waterfallColorRange = -1;
    updateDbRangeFromRefAndScale();

    // Diagnostics restart with the next session's data.
    m_calibDelta = 0.0f;
    m_calibSamples = 0;
    m_calibLogged = false;
    m_lastLoggedCalibDelta = 0.0f;
    m_geometryLoggedWithBins = false;

    // The band plan belongs to the frequency the radio reports; SpectrumController pushes it again.
    m_bandPlanName.clear();
    m_bandPlanSegments.clear();
    m_bandPlanMarkers.clear();
    updateBandPlanOverlay();

    // Hide frequency labels (paintEvent returns early when spanHz <= 0)
    if (m_freqScaleOverlay)
        m_freqScaleOverlay->setFrequencyRange(0, 0, 0, 0);

    update();
}

void PanadapterRhiWidget::setGridEnabled(bool enabled) {
    m_gridEnabled = enabled;
    update();
}

void PanadapterRhiWidget::setRefLevel(int level) {
    if (m_refLevel != level) {
        m_refLevel = level;
        updateDbRangeFromRefAndScale();
        update();
    }
}

void PanadapterRhiWidget::setWaterfallColorRange(int db) {
    // Out-of-range values (the -1 sentinel) fall back inside WaterfallGeometry::colorWindowFor.
    if (m_waterfallColorRange != db) {
        m_waterfallColorRange = db;
        update();
    }
}

void PanadapterRhiWidget::setScale(int scale) {
    // Scale range: 10-150 (per K4 documentation)
    // Higher values = more compressed display (signals appear weaker, wider dB range)
    // Lower values = more expanded display (signals appear stronger, narrower dB range)
    if (m_scale != scale && scale >= SpectrumDisplayLimits::ScaleMin && scale <= SpectrumDisplayLimits::ScaleMax) {
        m_scale = scale;
        updateDbRangeFromRefAndScale();
        update();
    }
}

void PanadapterRhiWidget::updateDbRangeFromRefAndScale() {
    // RefLevel is the bottom reference, scale is the dB range upward
    // Display shows from refLevel to (refLevel + scale)
    m_minDb = static_cast<float>(m_refLevel);
    m_maxDb = static_cast<float>(m_refLevel) + static_cast<float>(m_scale);

    updateDbmScaleOverlay();
}

void PanadapterRhiWidget::setSpan(int spanHz) {
    if (m_spanHz != spanHz && spanHz > 0) {
        m_spanHz = spanHz;
        updateFreqScaleOverlay();
        update();
    }
}

void PanadapterRhiWidget::setNotchFilter(bool enabled, int pitchHz) {
    if (m_notchEnabled != enabled || m_notchPitchHz != pitchHz) {
        m_notchEnabled = enabled;
        m_notchPitchHz = pitchHz;
        update();
    }
}

void PanadapterRhiWidget::setCursorVisible(bool visible) {
    if (m_cursorVisible != visible) {
        m_cursorVisible = visible;
        update();
    }
}

void PanadapterRhiWidget::setAmplitudeUnits(bool useSUnits) {
    if (m_dbmScaleOverlay) {
        m_dbmScaleOverlay->setUseSUnits(useSUnits);
    }
}

void PanadapterRhiWidget::setAveraging(int level) {
    level = std::clamp(level, 1, 20);
    if (m_averagingLevel == level)
        return;
    m_averagingLevel = level;
    m_tierAverager.setLength(level);
    m_traceAverager.setLength(level);
}

// Secondary VFO setters
void PanadapterRhiWidget::setSecondaryVfo(qint64 freq, int bwHz, const QString &mode, int ifShift, int dataSubMode) {
    m_secondaryTunedFreq = freq;
    m_secondaryFilterBw = bwHz;
    m_secondaryMode = SpectrumGeometry::modeFromString(mode);
    m_secondaryDataSubMode = SpectrumGeometry::dataSubModeFromInt(dataSubMode);
    m_secondaryIfShift = ifShift;
    update();
}

void PanadapterRhiWidget::setSecondaryVisible(bool visible) {
    if (m_secondaryVisible != visible) {
        m_secondaryVisible = visible;
        update();
    }
}

void PanadapterRhiWidget::setSecondaryPassbandColor(const QColor &color) {
    m_secondaryPassbandColor = color;
    update();
}

void PanadapterRhiWidget::setSecondaryMarkerColor(const QColor &color) {
    m_secondaryMarkerColor = color;
    update();
}

void PanadapterRhiWidget::setPassbandColor(const QColor &color) {
    m_passbandColor = color;
    update();
}

void PanadapterRhiWidget::setFrequencyMarkerColor(const QColor &color) {
    m_frequencyMarkerColor = color;
    update();
}

void PanadapterRhiWidget::setTxMarker(qint64 freq, bool visible) {
    if (m_txFreq != freq || m_txMarkerVisible != visible) {
        m_txFreq = freq;
        m_txMarkerVisible = visible;
        update();
    }
}

void PanadapterRhiWidget::setFskMarkTone(int toneHz) {
    if (m_fskMarkTone != toneHz) {
        m_fskMarkTone = toneHz;
        update();
    }
}

// Mouse events
void PanadapterRhiWidget::mousePressEvent(QMouseEvent *event) {
    if (event->button() == Qt::LeftButton) {
        m_isDragging = true;
        m_isRightDragging = false;
        qint64 freq = xToFreq(event->pos().x(), width());
        emit frequencyClicked(freq);
        event->accept();
    } else if (event->button() == Qt::RightButton) {
        m_isRightDragging = true;
        m_isDragging = false;
        qint64 freq = xToFreq(event->pos().x(), width());
        emit frequencyRightClicked(freq);
        event->accept();
    }
}

void PanadapterRhiWidget::mouseMoveEvent(QMouseEvent *event) {
    if (m_isDragging && (event->buttons() & Qt::LeftButton)) {
        int x = event->pos().x();
        int w = width();

        if (x < 0) {
            // Dragging past left edge → emit scroll signal (like wheel down)
            // Rate limit to prevent flooding: at most one scroll per 100ms
            if (!m_edgeScrollTimer.isValid() || m_edgeScrollTimer.elapsed() >= 100) {
                m_edgeScrollTimer.restart();
                emit frequencyScrolled(-1);
            }
        } else if (x > w) {
            // Dragging past right edge → emit scroll signal (like wheel up)
            if (!m_edgeScrollTimer.isValid() || m_edgeScrollTimer.elapsed() >= 100) {
                m_edgeScrollTimer.restart();
                emit frequencyScrolled(1);
            }
        } else {
            // Normal drag within display bounds
            qint64 freq = xToFreq(x, w);
            emit frequencyDragged(freq);
        }
        event->accept();
    } else if (m_isRightDragging && (event->buttons() & Qt::RightButton)) {
        int x = event->pos().x();
        int w = width();

        if (x < 0 || x > w) {
            // Held past an edge: keep stepping the right-drag VFO
            if (!m_edgeScrollTimer.isValid() || m_edgeScrollTimer.elapsed() >= 100) {
                m_edgeScrollTimer.restart();
                emit frequencyRightEdgeScrolled(x < 0 ? -1 : 1);
            }
        } else {
            // Normal drag within display bounds
            qint64 freq = xToFreq(x, w);
            emit frequencyRightDragged(freq);
        }
        event->accept();
    }
}

void PanadapterRhiWidget::mouseReleaseEvent(QMouseEvent *event) {
    if (event->button() == Qt::LeftButton) {
        m_isDragging = false;
        event->accept();
    } else if (event->button() == Qt::RightButton) {
        m_isRightDragging = false;
        event->accept();
    }
}

void PanadapterRhiWidget::wheelEvent(QWheelEvent *event) {
    int key = 0; // frequency (no modifier)
    if (event->modifiers() & Qt::ShiftModifier)
        key = 1; // scale
    else if (event->modifiers() & Qt::ControlModifier)
        key = 2; // ref level

    int steps = m_wheelAccumulator.accumulate(event, key);
    if (steps != 0) {
        switch (key) {
        case 1:
            emit scaleScrolled(steps);
            break;
        case 2:
            emit refLevelScrolled(steps);
            break;
        default:
            emit frequencyScrolled(steps);
            break;
        }
    }
    event->accept();
}
