// SPDX-License-Identifier: GPL-3.0-or-later
//
// Pure protocol and bidirectional sync logic for the Halibut Electronics HaliKey Pro USB serial
// console (/dump, /wpm, /tone, /mode, /swap, /status). Qt-free so it compiles under
// QK4_TESTS_ONLY and can be swept exhaustively without hardware.

#ifndef HALIKEY_PRO_PROTOCOL_H
#define HALIKEY_PRO_PROTOCOL_H

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace HaliKeyPro {

inline constexpr std::uint16_t kUsbVendorId = 0x2E8A;
inline constexpr std::uint16_t kUsbProductId = 0x10CD;
inline constexpr int kMinWpm = 5;
inline constexpr int kMaxWpm = 60;
inline constexpr int kDefaultRadioMinWpm = 8; // matches RadioUtils::KEYER_WPM_MIN
inline constexpr int kMinToneHz = 10;
inline constexpr int kMaxToneHz = 4000;
inline constexpr int kKeyerNote = 30;
inline constexpr int kPttNote = 31;

enum class Mode { Unknown, IambicA, IambicB, SoftwareKeyer, StraightKey };

struct SerialPortCandidate {
    std::string portName;
    std::uint16_t vendorId = 0;
    std::uint16_t productId = 0;
    bool hasVidPid = false;
    std::string serialNumber;
    std::string description;
    std::string manufacturer;
};

struct DeviceSnapshot {
    Mode mode = Mode::Unknown;
    int charWpm = 0;
    double wordWpm = 0.0;
    int toneHz = 0;
    std::optional<bool> swapPaddles;
    std::optional<bool> sidetoneEnabled;
    bool isPro = false;
};

namespace detail {

inline std::string toLower(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s)
        out.push_back(static_cast<char>(std::tolower(c)));
    return out;
}

inline std::string_view trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))
        s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
        s.remove_suffix(1);
    return s;
}

inline bool iequals(std::string_view a, std::string_view b) {
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    }
    return true;
}

inline bool icontains(std::string_view haystack, std::string_view needle) {
    if (needle.empty())
        return true;
    return toLower(haystack).find(toLower(needle)) != std::string::npos;
}

inline std::optional<double> parseDouble(std::string_view token) {
    token = trim(token);
    if (token.empty())
        return std::nullopt;
    std::string buf(token);
    char *end = nullptr;
    const double val = std::strtod(buf.c_str(), &end);
    if (end == buf.c_str() || !std::isfinite(val))
        return std::nullopt;
    return val;
}

inline std::optional<bool> parseBool(std::string_view token) {
    token = trim(token);
    if (iequals(token, "on") || iequals(token, "true") || iequals(token, "yes") || token == "1")
        return true;
    if (iequals(token, "off") || iequals(token, "false") || iequals(token, "no") || token == "0")
        return false;
    return std::nullopt;
}

inline std::vector<std::string_view> splitWords(std::string_view line) {
    std::vector<std::string_view> parts;
    std::size_t pos = 0;
    while (pos < line.size()) {
        while (pos < line.size() && std::isspace(static_cast<unsigned char>(line[pos])))
            ++pos;
        const std::size_t start = pos;
        while (pos < line.size() && !std::isspace(static_cast<unsigned char>(line[pos])))
            ++pos;
        if (pos > start)
            parts.push_back(line.substr(start, pos - start));
    }
    return parts;
}

inline bool isProCandidate(const SerialPortCandidate &p) {
    if (p.hasVidPid)
        return p.vendorId == kUsbVendorId && p.productId == kUsbProductId;
    return icontains(p.description, "HaliKey Pro");
}

inline bool isCalloutPort(std::string_view portName) {
    return portName.size() >= 3 && (portName.substr(0, 3) == "cu." || portName.find("/cu.") != std::string_view::npos);
}

inline bool isTtyDialInPort(std::string_view portName) {
    return portName.size() >= 4 &&
           (portName.substr(0, 4) == "tty." || portName.find("/tty.") != std::string_view::npos);
}

inline std::vector<const SerialPortCandidate *> preferCalloutPorts(const std::vector<const SerialPortCandidate *> &in) {
    // WHY prefer cu.* over tty.*: macOS exposes every USB CDC serial device twice (cu.* callout
    // and tty.* dial-in). Opening tty.* can block waiting for carrier detect, and counting both
    // would make a single device look ambiguous.
    bool hasCallout = false;
    for (const SerialPortCandidate *p : in) {
        if (isCalloutPort(p->portName)) {
            hasCallout = true;
            break;
        }
    }
    if (!hasCallout)
        return in;
    std::vector<const SerialPortCandidate *> filtered;
    filtered.reserve(in.size());
    for (const SerialPortCandidate *p : in) {
        if (!isTtyDialInPort(p->portName))
            filtered.push_back(p);
    }
    return filtered;
}

} // namespace detail

/// Extracts the 4-character device ID from a MIDI port name such as "HaliKey Pro-JJAY",
/// "HaliKey Pro-JJAY 1" (WinMM), or "HaliKey Pro-JJAY:HaliKey Pro-JJAY MIDI 1 20:0" (ALSA).
inline std::string extractDeviceId(std::string_view midiPortName) {
    const std::string lower = detail::toLower(midiPortName);
    const std::string_view prefixes[] = {"halikey pro-", "halikey pro_"};
    for (const std::string_view prefix : prefixes) {
        const std::size_t pos = lower.find(prefix);
        if (pos == std::string::npos)
            continue;
        std::size_t i = pos + prefix.size();
        const std::size_t start = i;
        while (i < midiPortName.size() && std::isalnum(static_cast<unsigned char>(midiPortName[i])))
            ++i;
        if (i > start)
            return std::string(midiPortName.substr(start, i - start));
    }
    return {};
}

/// Finds the USB serial port belonging to the given HaliKey Pro MIDI port. Only inspects HaliKey
/// Pro candidates (matching VID/PID 0x2E8A:0x10CD or product description) so unrelated serial
/// devices are never opened.
inline std::string matchSerialPort(std::string_view midiPortName, const std::vector<SerialPortCandidate> &ports) {
    std::vector<const SerialPortCandidate *> pros;
    for (const SerialPortCandidate &p : ports) {
        if (!p.portName.empty() && detail::isProCandidate(p))
            pros.push_back(&p);
    }
    if (pros.empty())
        return {};
    pros = detail::preferCalloutPorts(pros);

    const std::string id = extractDeviceId(midiPortName);
    if (!id.empty()) {
        for (const SerialPortCandidate *p : pros) {
            if (!p->serialNumber.empty() && detail::iequals(p->serialNumber, id))
                return p->portName;
        }
        for (const SerialPortCandidate *p : pros) {
            if (detail::icontains(p->portName, id))
                return p->portName;
        }
    }

    if (pros.size() == 1)
        return pros.front()->portName;
    return {};
}

inline int clampWpm(int wpm) {
    return std::clamp(wpm, kMinWpm, kMaxWpm);
}

inline int clampToneHz(int hz) {
    return std::clamp(hz, kMinToneHz, kMaxToneHz);
}

/// Formats a /wpm command. If the device currently uses Farnsworth spacing (wordWpm < charWpm),
/// preserves the same ratio — matching the physical Speed knob's documented behaviour.
inline std::string formatWpm(int wpm, double currentCharWpm = 0.0, double currentWordWpm = 0.0) {
    const int clamped = clampWpm(wpm);
    if (currentCharWpm > 0.0 && currentWordWpm > 0.0 && currentWordWpm < currentCharWpm - 0.5) {
        const int scaledWord =
            std::clamp(static_cast<int>(std::lround(clamped * (currentWordWpm / currentCharWpm))), kMinWpm, clamped);
        if (scaledWord < clamped)
            return "/wpm " + std::to_string(clamped) + " " + std::to_string(scaledWord) + "\r\n";
    }
    return "/wpm " + std::to_string(clamped) + "\r\n";
}

inline std::string formatTone(int hz) {
    return "/tone " + std::to_string(clampToneHz(hz)) + "\r\n";
}

inline std::string formatMode(char iambicMode) {
    return iambicMode == 'A' ? "/mode a\r\n" : "/mode b\r\n";
}

// WHY explicit on/off: bare "/swap" toggles the setting on the HaliKey Pro console.
inline std::string formatSwap(bool reversed) {
    return reversed ? "/swap on\r\n" : "/swap off\r\n";
}

/// Parses one line from `/dump` output (e.g. "/mode b", "/wpm 35 35", "/tone 450", "/swap off").
/// Returns true if the line was "/save" (the final line of `/dump`).
inline bool parseDumpLine(std::string_view rawLine, DeviceSnapshot &snap) {
    const std::string_view line = detail::trim(rawLine);
    if (line.empty() || line.front() != '/')
        return false;
    const auto words = detail::splitWords(line);
    if (words.empty())
        return false;

    const std::string_view cmd = words[0];
    if (detail::iequals(cmd, "/save"))
        return true;

    if (detail::iequals(cmd, "/mode") && words.size() >= 2) {
        if (detail::iequals(words[1], "a"))
            snap.mode = Mode::IambicA;
        else if (detail::iequals(words[1], "b"))
            snap.mode = Mode::IambicB;
        else if (detail::iequals(words[1], "sw"))
            snap.mode = Mode::SoftwareKeyer;
        else if (detail::iequals(words[1], "straight"))
            snap.mode = Mode::StraightKey;
    } else if (detail::iequals(cmd, "/wpm") && words.size() >= 2) {
        if (const auto c = detail::parseDouble(words[1])) {
            snap.charWpm = static_cast<int>(std::lround(*c));
            snap.wordWpm = *c;
            if (words.size() >= 3) {
                if (const auto w = detail::parseDouble(words[2]))
                    snap.wordWpm = *w;
            }
        }
    } else if (detail::iequals(cmd, "/tone") && words.size() >= 2) {
        if (const auto hz = detail::parseDouble(words[1]))
            snap.toneHz = static_cast<int>(std::lround(*hz));
    } else if (detail::iequals(cmd, "/swap") && words.size() >= 2) {
        if (const auto b = detail::parseBool(words[1]))
            snap.swapPaddles = *b;
    } else if (detail::iequals(cmd, "/sidetone") && words.size() >= 2) {
        if (const auto b = detail::parseBool(words[1]))
            snap.sidetoneEnabled = *b;
    }
    return false;
}

/// Parses `/status` key=value lines.
inline void parseStatusLine(std::string_view rawLine, DeviceSnapshot &snap) {
    const std::string_view line = detail::trim(rawLine);
    const std::size_t eq = line.find('=');
    if (eq == std::string_view::npos)
        return;
    const std::string_view key = line.substr(0, eq);
    const std::string_view val = line.substr(eq + 1);
    if (detail::iequals(key, "product")) {
        snap.isPro = detail::iequals(val, "pro");
    } else if (detail::iequals(key, "mode")) {
        if (detail::iequals(val, "Iambic A"))
            snap.mode = Mode::IambicA;
        else if (detail::iequals(val, "Iambic B"))
            snap.mode = Mode::IambicB;
        else if (detail::iequals(val, "Software Keyer"))
            snap.mode = Mode::SoftwareKeyer;
        else if (detail::iequals(val, "Straight Key"))
            snap.mode = Mode::StraightKey;
    }
}

/// Parses a `/wpm` response line: "Speed: character 35.0 wpm, word 35.0 wpm".
inline std::optional<std::pair<double, double>> parseWpmLine(std::string_view rawLine) {
    const std::string_view line = detail::trim(rawLine);
    const std::string lower = detail::toLower(line);
    const std::size_t charPos = lower.find("character");
    if (charPos == std::string::npos)
        return std::nullopt;
    const std::string_view afterChar = detail::trim(line.substr(charPos + 9));
    const auto charVal = detail::parseDouble(afterChar);
    if (!charVal || *charVal < kMinWpm || *charVal > kMaxWpm)
        return std::nullopt;

    double wordVal = *charVal;
    const std::size_t wordPos = lower.find("word", charPos + 9);
    if (wordPos != std::string::npos) {
        const std::string_view afterWord = detail::trim(line.substr(wordPos + 4));
        if (const auto w = detail::parseDouble(afterWord); w && *w >= kMinWpm && *w <= kMaxWpm)
            wordVal = *w;
    }
    return std::make_pair(*charVal, wordVal);
}

/// Bidirectional sync state between the K4 (source of truth on connect) and the HaliKey Pro serial
/// console. Tracks in-flight radio->device WPM writes so a stale poll response cannot bounce the
/// old speed back to the radio, while still detecting Speed knob turns immediately.
class SyncState {
public:
    static constexpr int kPendingPollGrace = 3;

    void reset() {
        m_dumpLoaded = false;
        m_device = {};
        m_pendingRadioWpm.reset();
        m_pendingPollsRemaining = 0;
    }

    bool isDumpLoaded() const { return m_dumpLoaded; }
    const DeviceSnapshot &device() const { return m_device; }

    void setRadioMinWpm(int minWpm) {
        if (minWpm >= kMinWpm && minWpm <= kMaxWpm)
            m_radioMinWpm = minWpm;
    }

    void setRadioWpm(int wpm) {
        if (wpm > 0)
            m_radioWpm = clampWpm(wpm);
    }

    void setRadioPitch(int hz) {
        if (hz > 0)
            m_radioPitchHz = clampToneHz(hz);
    }

    void setRadioPaddleParams(char iambicMode, bool reversed) {
        if (iambicMode == 'A' || iambicMode == 'B')
            m_radioIambic = iambicMode;
        m_radioReversed = reversed;
    }

    /// Called once `/dump` finishes after connecting. Mirrors current K4 state onto the device
    /// without sending commands that already match.
    std::vector<std::string> onInitialDumpComplete(const DeviceSnapshot &snap) {
        m_device = snap;
        m_dumpLoaded = true;
        m_pendingRadioWpm.reset();
        m_pendingPollsRemaining = 0;

        std::vector<std::string> cmds;
        if (m_radioWpm > 0) {
            if (auto cmd = applyRadioWpm(m_radioWpm))
                cmds.push_back(std::move(*cmd));
        }
        if (m_radioPitchHz > 0) {
            if (auto cmd = applyRadioPitch(m_radioPitchHz))
                cmds.push_back(std::move(*cmd));
        }
        if (m_radioIambic != 0 && m_radioReversed.has_value()) {
            auto paddleCmds = applyRadioPaddleParams(m_radioIambic, *m_radioReversed);
            for (auto &c : paddleCmds)
                cmds.push_back(std::move(c));
        }
        return cmds;
    }

    std::optional<std::string> onRadioWpmChanged(int wpm) {
        if (wpm <= 0)
            return std::nullopt;
        m_radioWpm = clampWpm(wpm);
        if (!m_dumpLoaded)
            return std::nullopt;
        return applyRadioWpm(m_radioWpm);
    }

    std::optional<std::string> onRadioPitchChanged(int hz) {
        if (hz <= 0)
            return std::nullopt;
        m_radioPitchHz = clampToneHz(hz);
        if (!m_dumpLoaded)
            return std::nullopt;
        return applyRadioPitch(m_radioPitchHz);
    }

    std::vector<std::string> onRadioPaddleParamsChanged(char iambicMode, bool reversed) {
        setRadioPaddleParams(iambicMode, reversed);
        if (!m_dumpLoaded || m_radioIambic == 0 || !m_radioReversed.has_value())
            return {};
        return applyRadioPaddleParams(m_radioIambic, *m_radioReversed);
    }

    /// Processes a `/wpm` poll response. Returns a WPM value to forward to the K4 (`KS`) only when
    /// the device's speed changed locally (e.g. the operator turned the Speed knob or used the
    /// on-device menu).
    std::optional<int> onDeviceWpmPolled(double charWpm, double wordWpm) {
        if (!m_dumpLoaded)
            return std::nullopt;
        const int wpm = clampWpm(static_cast<int>(std::lround(charWpm)));
        if (m_pendingRadioWpm.has_value()) {
            if (wpm == *m_pendingRadioWpm) {
                m_pendingRadioWpm.reset();
                m_pendingPollsRemaining = 0;
                m_device.charWpm = wpm;
                m_device.wordWpm = wordWpm;
                return std::nullopt;
            }
            if (m_pendingPollsRemaining > 0) {
                --m_pendingPollsRemaining;
                return std::nullopt;
            }
            // The device did not settle at the radio's speed (e.g. the operator moved the Speed
            // knob during the grace window) — adopt the device's speed.
            m_pendingRadioWpm.reset();
            m_device.charWpm = wpm;
            m_device.wordWpm = wordWpm;
            const int radioTarget = std::max(wpm, m_radioMinWpm);
            if (radioTarget == m_radioWpm)
                return std::nullopt;
            m_radioWpm = radioTarget;
            return radioTarget;
        }

        if (wpm != m_device.charWpm) {
            m_device.charWpm = wpm;
            m_device.wordWpm = wordWpm;
            const int radioTarget = std::max(wpm, m_radioMinWpm);
            if (radioTarget == m_radioWpm)
                return std::nullopt;
            m_radioWpm = radioTarget;
            return radioTarget;
        }
        m_device.wordWpm = wordWpm;
        return std::nullopt;
    }

private:
    std::optional<std::string> applyRadioWpm(int clampedWpm) {
        if (m_device.charWpm == clampedWpm)
            return std::nullopt;
        // WHY: HaliKey Pro runs down to 5 WPM while the K4 floors at 8 WPM. When the radio sits
        // at its floor and the Pro is below it (5-7 WPM), leave the Pro alone rather than pushing
        // /wpm 8 back over the operator's Speed knob.
        if (clampedWpm == m_radioMinWpm && m_device.charWpm > 0 && m_device.charWpm < m_radioMinWpm)
            return std::nullopt;
        std::string cmd = formatWpm(clampedWpm, m_device.charWpm, m_device.wordWpm);
        if (m_device.charWpm > 0 && m_device.wordWpm > 0.0 && m_device.wordWpm < m_device.charWpm - 0.5) {
            m_device.wordWpm =
                std::clamp(std::round(clampedWpm * (m_device.wordWpm / static_cast<double>(m_device.charWpm))),
                           static_cast<double>(kMinWpm), static_cast<double>(clampedWpm));
        } else {
            m_device.wordWpm = static_cast<double>(clampedWpm);
        }
        m_device.charWpm = clampedWpm;
        m_pendingRadioWpm = clampedWpm;
        m_pendingPollsRemaining = kPendingPollGrace;
        return cmd;
    }

    std::optional<std::string> applyRadioPitch(int clampedHz) {
        if (m_device.toneHz == clampedHz)
            return std::nullopt;
        m_device.toneHz = clampedHz;
        return formatTone(clampedHz);
    }

    std::vector<std::string> applyRadioPaddleParams(char iambicMode, bool reversed) {
        // WHY only when the device is already in Iambic A/B: do not yank an operator out of
        // Straight Key or Software Keyer mode when the K4 sends its KP frame.
        if (m_device.mode != Mode::IambicA && m_device.mode != Mode::IambicB)
            return {};

        std::vector<std::string> cmds;
        const Mode desiredMode = (iambicMode == 'A') ? Mode::IambicA : Mode::IambicB;
        if (m_device.mode != desiredMode) {
            m_device.mode = desiredMode;
            cmds.push_back(formatMode(iambicMode));
        }
        if (!m_device.swapPaddles.has_value() || *m_device.swapPaddles != reversed) {
            m_device.swapPaddles = reversed;
            cmds.push_back(formatSwap(reversed));
        }
        return cmds;
    }

    bool m_dumpLoaded = false;
    DeviceSnapshot m_device;
    int m_radioMinWpm = kDefaultRadioMinWpm;
    int m_radioWpm = 0;
    int m_radioPitchHz = 0;
    char m_radioIambic = 0;
    std::optional<bool> m_radioReversed;
    std::optional<int> m_pendingRadioWpm;
    int m_pendingPollsRemaining = 0;
};

} // namespace HaliKeyPro

#endif // HALIKEY_PRO_PROTOCOL_H
