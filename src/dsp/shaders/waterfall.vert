#version 440

layout(location = 0) in vec2 position;
layout(location = 1) in vec2 texCoord;

layout(location = 0) out vec2 fragTexCoord;

layout(std140, binding = 0) uniform buf {
    float scrollOffset;     // Oldest visible row, as a fraction of stored rows
    float binCount;         // Full tier bin count (e.g., 1024)
    float textureWidth;     // Texture width (e.g., 4096)
    float tierSpanHz;       // Full tier bandwidth in Hz
    float spanHz;           // Display span in Hz
    float visibleFraction;  // Rows drawn / rows stored
    float storedRows;       // Rows in the texture; 0.0 disables the V snap
    float colorLow;         // Palette position = clamp((texel - colorLow) * colorGain, 0, 1)
    float colorGain;
    float rowShift;         // Rows added to V so row edges land on physical pixels (vertex stage)
    float scrollPhase;      // Sub-row scroll residual added to V, <= 0 (vertex stage)
    float binsPerPixel;     // Bins one column covers; above 1.0 the fragment stage keeps their peak
    float tapSlackRows;     // Rows the taps may reach below the oldest visible row (fragment stage)
    float pad0, pad1, pad2; // std140 block padding; see RhiUtils::WaterfallUniforms
};

void main() {
    gl_Position = vec4(position, 0.0, 1.0);

    // The texture stores more history than is shown. Scale the quad's 0..1 t across only the
    // visible slice, so the rows on screen are the newest ones and each maps to one physical pixel;
    // V wraps, which is what makes the ring buffer scroll.
    // rowShift (a fraction of a row, <= 0) moves the row edges onto the panel's physical pixel grid
    // when rows are several device pixels tall; WaterfallGeometry::rowShiftFor explains it.
    // scrollPhase is already a fraction of the ring, not a row count: the ring advances a whole row
    // the instant one arrives, and this pulls V back toward the older rows and releases it to zero
    // over the row interval, so the picture travels smoothly between frames instead of lurching a
    // whole row at a time (WaterfallGeometry::scrollPhaseFor).
    float shift = storedRows > 0.0 ? rowShift / storedRows : 0.0;
    fragTexCoord = vec2(texCoord.x, texCoord.y * visibleFraction + scrollOffset + shift + scrollPhase);
}
