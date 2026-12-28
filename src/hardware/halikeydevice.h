#ifndef HALIKEYDEVICE_H
#define HALIKEYDEVICE_H

#include "utils/spscring.h"
#include "utils/threadwake.h"

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QThread>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>

class HaliKeyProConsole;
class HaliKeyWorkerBase;
struct HaliKeyMidiSink;

struct HaliKeyPortInfo {
    QString portName;
};

/**
 * @brief Owner of the HaliKey CW paddle device. Creates a worker (V1.4 serial or MIDI — see
 *        HaliKeyWorkerBase) on `m_workerThread` and passes its paddle input straight through.
 *        What a paddle MEANS is the caller's business — see CwController.
 *
 * Neither path is debounced or queued here, because the keyer timestamps each edge on arrival:
 *   - V1.4 serial: the worker polls the lines every 1 ms through SerialLinePoller (rest state at
 *     open, 20 ms debounce for a straight key only) and emits paddleChanged on its own thread.
 *   - MIDI: raw messages reach the sink set by setMidiSink() on RtMidi's thread. There is no
 *     electrical bounce in a MIDI message stream.
 */
class HalikeyDevice : public QObject {
    Q_OBJECT

public:
    // deviceType: 0 = V1.4 serial, 1 = MIDI, 2 = HaliKey Pro. HardwareController passes
    // the current RadioSettings value at construction and re-sets it
    // via setDeviceType() when settings change — this device class
    // never reads RadioSettings itself, keeping the hardware layer
    // decoupled from the settings singleton.
    explicit HalikeyDevice(int deviceType, QObject *parent = nullptr);
    ~HalikeyDevice();

    // Port management
    bool openPort(const QString &portName);
    void closePort();
    bool isConnected() const;
    bool isProSerialSyncActive() const { return m_proSerialSyncActive; }
    QString portName() const;

    // Updates the worker variant used on the next openPort(). Does not
    // re-open an in-flight connection — callers that want a live switch
    // should closePort() + openPort() themselves.
    void setDeviceType(int deviceType) { m_deviceType = deviceType; }
    int deviceType() const { return m_deviceType; }

    // HaliKey Pro USB serial console sync (WPM, pitch, Iambic A/B + paddle orientation).
    void setProSyncEnabled(bool enabled);
    void setProRadioWpm(int wpm);
    void setProRadioPitch(int hz);
    void setProRadioPaddleParams(QChar iambicMode, bool reversed);

    // Available ports
    static QStringList availablePorts();
    static QList<HaliKeyPortInfo> availablePortsDetailed();
    static QStringList availableMidiDevices();

    // Raw MIDI messages, delivered on RtMidi's thread as they arrive (MIDI device type only).
    // CwController points this at the keyer. Thread-safe; may be set before or after openPort().
    void setMidiSink(std::function<void(int status, int note, int velocity, double deltaTime)> sink);

    // Straight key / external keyer on the dit line (serial: 20 ms debounce, dah line ignored).
    void setStraightKey(bool straight);

    /// Whether this transport has a PTT contact. Both do, by the device maker's rule (#208): one
    /// contact means CW in CW and PTT in a voice mode, and the receiving software decides which.
    /// MIDI reports it as a note of its own (31) alongside the lever's note 20; the serial device
    /// has only the CTS line, which the pedal and the dit lever share. That sharing is not an
    /// ambiguity here: in a voice mode the keyer is inhibited (hardware/cwgate.h), so a CTS closure
    /// has no CW meaning left to confuse it with. See controllers/cwcontroller.h.
    bool supportsPttContact() const { return true; }

    // The device's PTT contact: MoMIDI note 31, or the serial CTS line. Off until asked for,
    // because reporting it costs a lock-free push and a wake-up on a real-time thread and nothing
    // wants it in CW.
    void setPttContactWanted(bool wanted);

    /// Any thread, including a real-time one: one edge of a PTT contact. Published lock-free and
    /// re-emitted as pttContactChanged() on this object's thread.
    // WHY single-producer is safe: only one transport is open at a time, so only one device thread
    // ever posts here (SpscRing is single-producer by contract).
    void postPttContact(bool pressed) noexcept QK4_NONBLOCKING;

signals:
    void connected();
    void disconnected();
    void connectionError(const QString &error);

    // V1.4 serial: one paddle line changed. See HaliKeyWorkerBase::paddleChanged. Emitted on the
    // worker thread.
    void paddleChanged(bool dah, bool asserted, double deltaTime);

    // A PTT contact on the device closed or opened. Emitted on THIS object's thread, and only for
    // the port that is open now: closePort() stops accepting and discards anything still queued, so
    // no press can arrive after disconnected() with no release to follow it. What it means is the
    // receiver's business — see controllers/devicepttcontroller.h.
    void pttContactChanged(bool pressed);

    // HaliKey Pro serial console: operator changed WPM on the device (Speed knob or OLED menu).
    void proDeviceWpmChanged(int wpm);
    void proSerialSyncActiveChanged(bool active);

private:
    void drainPttContacts(); // this object's thread, via m_pttWake
    bool isMidiTransport() const { return m_deviceType == 1 || m_deviceType == 2; }

    std::shared_ptr<HaliKeyMidiSink> m_midiSink;
    std::function<void(int, int, int, double)> m_keyerMidiSink; // what setMidiSink() was given
    QThread *m_workerThread = nullptr;
    HaliKeyWorkerBase *m_worker = nullptr;
    HaliKeyProConsole *m_proConsole = nullptr;
    std::shared_ptr<std::atomic<std::int64_t>> m_proKeyingActivityNs;

    QString m_portName;
    bool m_connected = false;
    bool m_proSyncEnabled = true;
    bool m_proSerialSyncActive = false;
    int m_proRadioWpm = 0;
    int m_proRadioPitchHz = 0;
    QChar m_proRadioIambic;
    bool m_proRadioReversed = false;
    bool m_hasProRadioPaddleParams = false;
    int m_deviceType = 0; // 0 = V1.4 serial, 1 = MIDI, 2 = HaliKey Pro. Set via ctor / setDeviceType.
    std::atomic<bool> m_straightKey{false};

    // The PTT contact path. A real-time thread may not emit a queued signal (CONVENTIONS Rule 16),
    // so an edge is pushed here and the owning thread is poked through ThreadWake.
    SpscRing<bool, 16> m_pttEdges;
    ThreadWake *m_pttWake = nullptr;         // child of this object, on its thread
    std::atomic<bool> m_pttWanted{false};    // the operator's option, via setPttContactWanted
    std::atomic<bool> m_pttAccepting{false}; // false between closePort() and the next openPort()
};

#endif // HALIKEYDEVICE_H
