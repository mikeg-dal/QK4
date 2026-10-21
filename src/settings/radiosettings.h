#ifndef RADIOSETTINGS_H
#define RADIOSETTINGS_H

#include "logging/logrules.h"
#include "models/radiostate/spectrumdisplaystate.h"
#include <QMap>
#include <QObject>
#include <QSettings>
#include <QString>
#include <QVector>

#include "network/protocol.h"

// Macro entry for programmable function keys
struct MacroEntry {
    QString functionId; // "PF1", "Fn.F1", "K-pod.1T", etc.
    QString label;      // Custom label or empty
    QString command;    // CAT command or empty
};

// RX EQ preset entry (8-band graphic equalizer)
struct EqPreset {
    QString name;       // User-defined name ("SSB", "CW", etc.)
    QVector<int> bands; // 8 values, -16 to +16 dB

    bool isEmpty() const { return bands.isEmpty() || name.isEmpty(); }
};

inline constexpr quint16 kDefaultDxClusterPort = 7000;
inline constexpr quint16 kDefaultKpa1500Port = 1500;

struct DxClusterEntry {
    QString host;
    quint16 port = kDefaultDxClusterPort;
    bool autoConnect = false;
};

struct RadioEntry {
    QString name;
    QString host;
    QString password; // Password (used as PSK when TLS enabled)
    quint16 port = K4Protocol::DEFAULT_PORT;
    bool useTls = false; // Use TLS/PSK encryption (port 9204)
    QString identity;    // TLS-PSK identity (optional, empty = default)
    // Ranges are the K4 Programmer's Reference D12; RadioSettings clamps every entry to them when it
    // is saved or loaded.
    // EM: 0=RAW S32LE (24-bit), 1=RAW S16LE, 2/3=Opus (same bitstream, int vs float decode). The
    // radio's default is EM3. See docs/k4-protocol-quirks.md -> "Audio encode modes EM0-EM3".
    static constexpr int EncodeModeMin = 0;
    static constexpr int EncodeModeMax = 3;
    static constexpr int EncodeModeDefault = 3;
    // SL: remote streaming audio latency, 0-7; the radio's default is 3.
    static constexpr int StreamingLatencyMin = 0;
    static constexpr int StreamingLatencyMax = 7;
    static constexpr int StreamingLatencyDefault = 3;
    // #FPS: desired panadapter frame rate. QK4 asks for 15 unless the operator chose another.
    static constexpr int DisplayFpsMin = SpectrumDisplayLimits::FpsMin;
    static constexpr int DisplayFpsMax = SpectrumDisplayLimits::FpsMax;
    static constexpr int DisplayFpsDefault = 15;

    int encodeMode = EncodeModeDefault;
    int streamingLatency = StreamingLatencyDefault;
    int displayFps = DisplayFpsDefault;

    // Connect to this radio automatically when QK4 starts.
    //
    // AT MOST ONE radio may have this set. The rule is enforced in RadioSettings rather than in
    // the dialog, because settings can also be edited by hand or restored from a backup, and a
    // second flagged radio would make startup depend on list order.
    bool connectAtStartup = false;

    bool operator==(const RadioEntry &other) const {
        return name == other.name && host == other.host && port == other.port;
    }
};

class RadioSettings : public QObject {
    Q_OBJECT

public:
    static RadioSettings *instance();

    QVector<RadioEntry> radios() const;

    // The radio to connect to at startup, or -1 if none is flagged. Returns the FIRST flagged
    // entry; setConnectAtStartupRadio keeps that unique, and load() repairs a file that is not.
    int connectAtStartupIndex() const;

    // Index of the saved radio with this name, or -1. Case-insensitive, because the name is typed
    // on a command line or into a desktop shortcut, where matching the stored capitalisation
    // exactly is a needless way to fail.
    int indexOfRadioNamed(const QString &name) const;

    // Flags one radio and clears every other. Pass -1 to disable auto-connect entirely.
    void setConnectAtStartupRadio(int index);
    void addRadio(const RadioEntry &radio);
    void removeRadio(int index);
    void updateRadio(int index, const RadioEntry &radio);

    int lastSelectedIndex() const;
    void setLastSelectedIndex(int index);

    bool kpodEnabled() const;
    void setKpodEnabled(bool enabled);

    // KPA1500 Amplifier settings
    QString kpa1500Host() const;
    void setKpa1500Host(const QString &host);
    quint16 kpa1500Port() const;
    void setKpa1500Port(quint16 port);
    bool kpa1500Enabled() const;
    void setKpa1500Enabled(bool enabled);
    int kpa1500PollInterval() const;
    void setKpa1500PollInterval(int intervalMs);

    // Audio output settings
    int volume() const;
    void setVolume(int value); // 0-100, default 45
    int subVolume() const;
    void setSubVolume(int value); // 0-100, default 45 (Sub RX / VFO B)

    // Audio input (microphone) settings
    int micGain() const;
    void setMicGain(int value); // 0-100, default 25
    QString micDevice() const;
    void setMicDevice(const QString &deviceId);

    // Audio output (speaker) settings
    QString speakerDevice() const;
    void setSpeakerDevice(const QString &deviceId);

    // CAT Server settings (local TCP server for external apps)
    bool catServerEnabled() const;
    void setCatServerEnabled(bool enabled);
    quint16 catServerPort() const;
    void setCatServerPort(quint16 port);

    // TCI server settings (WebSocket server carrying both CAT and audio for WSJT-X and friends).
    // Off by default: an always-on listener would change behaviour for every user, and TCI is
    // additive - the CAT server on 9299 keeps working untouched.
    bool tciServerEnabled() const;
    void setTciServerEnabled(bool enabled);
    quint16 tciServerPort() const;
    void setTciServerPort(quint16 port);
    // Audio is the expensive half and CAT-only is a legitimate configuration, so it is separately
    // switchable. Defaults on, because carrying audio is the reason the TCI server exists.
    bool tciAudioEnabled() const;
    void setTciAudioEnabled(bool enabled);
    // Transmit level for audio arriving FROM a TCI client, separate from Mic Gain.
    //
    // WHY SEPARATE: both feed the same encoder, but a microphone and a digital-mode program are
    // nowhere near the same level - WSJT-X sends at or near full scale. Sharing one control meant a
    // slider calibrated for one overdrove or starved the other, with no position that served both.
    int tciTxGain() const;
    void setTciTxGain(int value); // 0-100, default 25

    // RX playback boost above the MAIN/SUB sliders, in dB: 0, 3, 6, 9 or 12 (default 0).
    int rxAudioBoostDb() const;
    void setRxAudioBoostDb(int db);

    // Macro settings
    QMap<QString, MacroEntry> macros() const;
    MacroEntry macro(const QString &functionId) const;
    void setMacro(const QString &functionId, const QString &label, const QString &command);

    // HaliKey CW Keyer settings
    QString halikeyPortName() const;
    void setHalikeyPortName(const QString &portName);
    int halikeyDeviceType() const;
    void setHalikeyDeviceType(int type); // 0=V14, 1=HaliKey MIDI, 2=HaliKey Pro, 3=Vail
    int sidetoneVolume() const;
    void setSidetoneVolume(int value); // 0-100, default 30
    // HaliKey keyer (PaddleKeyer). Mode: 0 = follow the K4's Iambic A/B (KP), 1 = Plain Iambic,
    // 2 = Ultimatic.
    int halikeyKeyerMode() const;
    void setHalikeyKeyerMode(int mode);
    bool halikeyStraightKey() const; // a straight key or external keyer on the dit line
    void setHalikeyStraightKey(bool straight);
    bool halikeyPtt() const; // MIDI only: its PTT input keys the transmitter in voice modes
    void setHalikeyPtt(bool enabled);
    int halikeyDitMemoryDelay() const; // Iambic B dit memory delay, percent 0-100, default 33
    void setHalikeyDitMemoryDelay(int percent);
    bool halikeyMuteRadioMonitor() const; // mute the K4's CW monitor during each burst
    void setHalikeyMuteRadioMonitor(bool mute);
    bool halikeyProSync() const; // sync WPM, pitch, and paddle settings over HaliKey Pro USB serial
    void setHalikeyProSync(bool enabled);
    // Vail: false = the adapter's own buzzer (default), true = QK4's computer sidetone.
    bool vailComputerSidetone() const;
    void setVailComputerSidetone(bool enabled);

    // DX Cluster settings
    QVector<DxClusterEntry> dxClusters() const;
    void addDxCluster(const DxClusterEntry &entry);
    void removeDxCluster(int index);
    void updateDxCluster(int index, const DxClusterEntry &entry);
    int dxClusterSpotAge() const;
    void setDxClusterSpotAge(int seconds);
    QString dxClusterCallsign() const;
    void setDxClusterCallsign(const QString &callsign);
    int dxClusterSpotFontSize() const;
    void setDxClusterSpotFontSize(int sizePx);

    // RX EQ Presets (4 slots)
    EqPreset rxEqPreset(int index) const;                  // Get preset 0-3
    void setRxEqPreset(int index, const EqPreset &preset); // Set preset 0-3
    void clearRxEqPreset(int index);                       // Clear preset 0-3

    // TX EQ Presets (4 slots)
    EqPreset txEqPreset(int index) const;                  // Get preset 0-3
    void setTxEqPreset(int index, const EqPreset &preset); // Set preset 0-3
    void clearTxEqPreset(int index);                       // Clear preset 0-3

    // KPOD+ encode mode (KZ/KX). Keyer speed, CW pitch, iambic mode and paddle
    // orientation are no longer stored — the KPOD+ mirrors the connected K4.
    int kpodPlusEncodeMode() const;
    void setKpodPlusEncodeMode(int mode); // 0=KZ, 1=KX

    // CW/data text-decode popup font size (per receiver, pixel value)
    int textDecodeFontSize(bool subRx) const;
    void setTextDecodeFontSize(bool subRx, int sizePx);

    // Waterfall SPEED: the operator's level, 1 (slowest) to 10 (fastest), indexing
    // WaterfallGeometry::SpeedLevels; 3 is Fill. A QK4 display setting, the same for every radio;
    // anything outside the ladder reads as Fill. Seconds of history are deliberately NOT stored or
    // shown - what a level comes to depends on the window height, the #WFH split and the radio's
    // measured frame rate, so a seconds-valued key moved on its own as any of those drifted.
    int waterfallSpeedLevel() const;
    void setWaterfallSpeedLevel(int level);

    // Station / operator info
    int iaruRegion() const; // 1, 2, or 3 — drives the panadapter band-plan overlay
    void setIaruRegion(int region);
    QString callSign() const;
    void setCallSign(const QString &callSign);
    QString gridSquare() const;
    void setGridSquare(const QString &grid);
    QString operatorName() const;
    void setOperatorName(const QString &name);
    QString qth() const;
    void setQth(const QString &qth);
    bool bandPlanOverlayEnabled() const;
    void setBandPlanOverlayEnabled(bool enabled);

    // Status-bar temperature unit. Display-only: the warn/critical thresholds stay in Celsius,
    // so a given heatsink temperature keeps its colour whichever unit is shown.
    bool temperatureInFahrenheit() const;
    void setTemperatureInFahrenheit(bool fahrenheit);

    // Interface scale, in percent: one of kInterfaceScales, or kInterfaceScaleAuto to fit the
    // screen. Qt reads the scale once, before QApplication exists, so a change applies at the next
    // launch — see startupInterfaceScale() and settings/interfacescale.h.
    static constexpr int kInterfaceScaleAuto = 0;
    static constexpr int kInterfaceScales[] = {75, 80, 90, 100, 110, 125, 150};
    int interfaceScale() const;
    void setInterfaceScale(int percent);
    // The factor Auto last fitted to the screen, 0.5 to 1.25.
    double autoScaleFactor() const;
    void setAutoScaleFactor(double factor);
    // The factor to start with, read before QApplication exists and so without this singleton —
    // from the same store, spelled the same way.
    static double startupInterfaceScale(bool *isAuto = nullptr);

    // Diagnostics logging (Options -> Diagnostics). The log file is off until the operator turns
    // it on. Level is a Logging::levelId ("warnings", "normal", "everything"); groups are
    // Logging::groups() ids. Bench items are deliberately not saved: they are high-volume, so they
    // switch themselves off at the next launch.
    bool logFileEnabled() const;
    void setLogFileEnabled(bool enabled);
    QString logLevel() const;
    void setLogLevel(const QString &level);
    QStringList logGroups() const;
    void setLogGroups(const QStringList &groups);
    QStringList logBench() const;
    void setLogBench(const QStringList &bench);
    // The four above as one value, ready for Logging::apply().
    Logging::LogConfig logConfig() const;

signals:
    void radiosChanged();
    void waterfallSpeedChanged(int level);
    void kpodEnabledChanged(bool enabled);
    void kpa1500EnabledChanged(bool enabled);
    void kpa1500SettingsChanged();
    void kpa1500PollIntervalChanged(int intervalMs);
    void micGainChanged(int value);
    void speakerDeviceChanged(const QString &deviceId);
    void catServerEnabledChanged(bool enabled);
    void catServerPortChanged(quint16 port);
    void tciServerEnabledChanged(bool enabled);
    void tciServerPortChanged(quint16 port);
    void tciAudioEnabledChanged(bool enabled);
    void macrosChanged();
    void halikeyDeviceTypeChanged(int type);
    void sidetoneVolumeChanged(int value);
    void halikeyKeyerModeChanged(int mode);
    void halikeyStraightKeyChanged(bool straight);
    void halikeyPttChanged(bool enabled);
    void halikeyDitMemoryDelayChanged(int percent);
    void halikeyMuteRadioMonitorChanged(bool mute);
    void halikeyProSyncChanged(bool enabled);
    void vailComputerSidetoneChanged(bool enabled);
    void dxClusterSettingsChanged();
    void iaruRegionChanged(int region);
    void bandPlanOverlayEnabledChanged(bool enabled);
    void interfaceScaleChanged(int percent);
    void loggingChanged();

private:
    explicit RadioSettings(QObject *parent = nullptr);
    void load();
    void save();
    void sortRadios();
    static quint16 defaultRadioPort(bool useTls);
    static RadioEntry sanitized(RadioEntry radio);
    static DxClusterEntry sanitized(DxClusterEntry entry);

    QVector<RadioEntry> m_radios;
    int m_lastSelectedIndex;
    bool m_kpodEnabled;

    // KPA1500 settings
    QString m_kpa1500Host;
    quint16 m_kpa1500Port = kDefaultKpa1500Port;
    bool m_kpa1500Enabled = false;
    int m_kpa1500PollInterval = 300; // Default: 300ms for responsive meters

    // CAT Server settings
    bool m_catServerEnabled = false;
    quint16 m_catServerPort = 9299;

    // TCI server settings. 50001 is the TCI convention and what WSJT-X defaults to.
    bool m_tciServerEnabled = false;
    quint16 m_tciServerPort = 50001;
    bool m_tciAudioEnabled = true;

    // HaliKey settings
    QString m_halikeyPortName;
    int m_halikeyDeviceType = 0; // 0=V14, 1=HaliKey MIDI, 2=HaliKey Pro, 3=Vail
    int m_sidetoneVolume = 30;   // Default 30%
    int m_halikeyKeyerMode = 0;
    bool m_halikeyStraightKey = false;
    bool m_halikeyPtt = false; // off unless the operator asks: it transmits without the keyboard
    int m_halikeyDitMemoryDelay = 33;
    bool m_halikeyMuteRadioMonitor = false;
    bool m_halikeyProSync = true;
    bool m_vailComputerSidetone = false;

    // Macro settings
    QMap<QString, MacroEntry> m_macros;

    // RX EQ Presets (4 slots)
    EqPreset m_rxEqPresets[4];

    // TX EQ Presets (4 slots)
    EqPreset m_txEqPresets[4];

    // DX Cluster settings
    QVector<DxClusterEntry> m_dxClusters;
    int m_dxClusterSpotAge = 600; // Default 10 minutes
    QString m_dxClusterCallsign;
    int m_dxClusterSpotFontSize = 11; // K4Styles::Dimensions::FontSizeSpot default; clamped to FontSizeSpot{Min,Max}

    // KPOD+ encode mode (0=KZ, 1=KX). Keyer speed / CW pitch / iambic mode /
    // paddle orientation are not stored — the KPOD+ mirrors the K4.
    int m_kpodPlusEncodeMode = 0;

    QStringList m_logBench; // session only, see logBench()

    QSettings m_settings;
};

#endif // RADIOSETTINGS_H
