#include "halikeydevice.h"
#include "logging/logcategories.h"
#include "logging/logsink.h"
#include "halikey_pro_protocol.h"
#include "halikeymidiworker.h"
#include "halikeyportscan.h"
#include "halikeyproconsole.h"
#include "halikeyv14worker.h"
#include "halikeyworkerbase.h"
#include "utils/threadshutdown.h"
#include <QDebug>
#include <QMetaObject>
#include <QSerialPortInfo>
#include <RtMidi.h>
#include <chrono>

namespace {
// WHY 1 s: the serial worker sees its stop request within one 1 ms poll, and prepareShutdown() has
// already closed a MIDI port before the join. The rest is closing the port handle.
constexpr std::chrono::milliseconds kWorkerStopTimeout{1000};
// MoMIDI note 31 is the PTT input (notes 20/21 are the paddle levers, 30 a straight key).
constexpr int kMidiPttNote = HaliKeyPro::kPttNote;

std::int64_t steadyNowNs() noexcept {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
} // namespace

HalikeyDevice::HalikeyDevice(int deviceType, QObject *parent)
    : QObject(parent), m_midiSink(std::make_shared<HaliKeyMidiSink>()),
      m_proKeyingActivityNs(std::make_shared<std::atomic<std::int64_t>>(0)), m_deviceType(deviceType),
      m_pttWake(new ThreadWake(this)) {
    connect(m_pttWake, &ThreadWake::woken, this, &HalikeyDevice::drainPttContacts);
}

void HalikeyDevice::setMidiSink(std::function<void(int, int, int, double)> sink) {
    m_keyerMidiSink = std::move(sink);
    // WHY the device wraps the caller's sink instead of handing it to the worker directly: note 31
    // is this device's PTT input, and a worker reports while something else decides
    // (src/hardware/README.md). Every message still reaches the keyer, mapped or not, because it
    // counts its deltas from the previous note.
    m_midiSink->set([this](int status, int note, int velocity, double deltaTime) {
        if (note == HaliKeyPro::kKeyerNote && (status == 0x90 || status == 0x80)) {
            m_proKeyingActivityNs->store(steadyNowNs(), std::memory_order_release);
        }
        if (note == kMidiPttNote && (status == 0x90 || status == 0x80)) {
            // WHY 0x90 is a press whatever its velocity: only 0x80 releases, as the keyer's own
            // decoding has it. The option is checked here so an unwanted contact costs one atomic
            // load on RtMidi's real-time thread and nothing else.
            if (m_pttWanted.load(std::memory_order_acquire))
                postPttContact(status == 0x90);
        }
        if (m_keyerMidiSink)
            m_keyerMidiSink(status, note, velocity, deltaTime);
    });
}

void HalikeyDevice::setPttContactWanted(bool wanted) {
    m_pttWanted.store(wanted, std::memory_order_release);
}

void HalikeyDevice::postPttContact(bool pressed) noexcept {
    if (!m_pttAccepting.load(std::memory_order_acquire))
        return; // the port is closed, or being closed; a stale press must never key
    if (m_pttEdges.push(pressed))
        m_pttWake->wake();
    // A full ring means 16 unread edges, which a human switch cannot produce; dropping the newest
    // is right, because the ones already queued include the press this release belongs to.
}

void HalikeyDevice::drainPttContacts() {
    bool pressed = false;
    while (m_pttEdges.pop(pressed))
        emit pttContactChanged(pressed);
}

void HalikeyDevice::setStraightKey(bool straight) {
    m_straightKey.store(straight, std::memory_order_release);
    if (m_worker)
        m_worker->setStraightKey(straight);
}

HalikeyDevice::~HalikeyDevice() {
    closePort();
}

bool HalikeyDevice::openPort(const QString &portName) {
    // Unconditionally, not only when connected: a worker still opening has not reported
    // portOpened yet, and replacing it without a teardown would orphan its thread.
    closePort();

    m_portName = portName;
    m_pttAccepting.store(true, std::memory_order_release);

    // Create worker based on injected device type (0 = V1.4, 1 = MIDI, 2 = HaliKey Pro)
    const bool midiTransport = isMidiTransport();
    const bool isPro = (m_deviceType == HaliKeyPortScan::kProType);
    if (midiTransport) {
        m_worker = new HaliKeyMidiWorker(portName, m_midiSink);
    } else {
        m_worker = new HaliKeyV14Worker(portName);
    }

    m_workerThread = new QThread(this);
    m_workerThread->setObjectName(QStringLiteral("HaliKey"));
    Logging::markRealtimeOnStart(m_workerThread);
    m_worker->moveToThread(m_workerThread);

    // Straight through, on the worker thread: the keyer stamps the edge on arrival.
    connect(m_worker, &HaliKeyWorkerBase::paddleChanged, this, &HalikeyDevice::paddleChanged, Qt::DirectConnection);

    if (!midiTransport) {
        // The serial device's PTT contact is the dit line itself. WHY a SECOND connection rather
        // than a lambda wrapping the one above: that one is the CW keying hot path and is left
        // byte-for-byte as it was, so nothing here can change an element's timing. The MIDI worker
        // never emits paddleChanged (it reports through the sink), so this is wired only for serial
        // and no transport check runs on the worker thread.
        //
        // WHY the dit line and not the dah: on this hardware CTS carries the dit lever AND the
        // pedal, and DCD/DSR carry the dah. The MIDI device behaves the same way — note 31 arrives
        // with the tip/sleeve contact, never with the ring — so one contact keys PTT on both
        // transports and the dah lever never does.
        connect(
            m_worker, &HaliKeyWorkerBase::paddleChanged, this,
            [this](bool dah, bool asserted, double) {
                if (dah)
                    return;
                if (!m_pttWanted.load(std::memory_order_acquire))
                    return;
                postPttContact(asserted);
            },
            Qt::DirectConnection);
    }
    m_worker->setStraightKey(m_straightKey.load(std::memory_order_acquire));

    if (isPro) {
        // Runs on m_workerThread (normal priority for MIDI workers), never on RtMidi's RT thread.
        m_proConsole = new HaliKeyProConsole(m_proKeyingActivityNs);
        m_proConsole->moveToThread(m_workerThread);
        connect(m_proConsole, &HaliKeyProConsole::deviceWpmChanged, this, &HalikeyDevice::proDeviceWpmChanged,
                Qt::QueuedConnection);
        connect(
            m_proConsole, &HaliKeyProConsole::serialSyncActiveChanged, this,
            [this](bool active) {
                if (m_proSerialSyncActive != active) {
                    m_proSerialSyncActive = active;
                    emit proSerialSyncActiveChanged(active);
                }
            },
            Qt::QueuedConnection);
        connect(m_workerThread, &QThread::finished, m_proConsole, &QObject::deleteLater);
    }

    connect(m_worker, &HaliKeyWorkerBase::portOpened, this, [this, isPro]() {
        const char *label = isPro ? "(HaliKey Pro)" : (isMidiTransport() ? "(MIDI)" : "(V1.4 serial)");
        qCInfo(lcCwHalikey) << "HaliKey opened on" << m_portName << label;
        m_connected = true;
        if (m_proConsole && m_proSyncEnabled) {
            if (m_proRadioWpm > 0)
                QMetaObject::invokeMethod(m_proConsole, &HaliKeyProConsole::setRadioWpm, Qt::QueuedConnection,
                                          m_proRadioWpm);
            if (m_proRadioPitchHz > 0)
                QMetaObject::invokeMethod(m_proConsole, &HaliKeyProConsole::setRadioPitch, Qt::QueuedConnection,
                                          m_proRadioPitchHz);
            if (m_hasProRadioPaddleParams)
                QMetaObject::invokeMethod(m_proConsole, &HaliKeyProConsole::setRadioPaddleParams, Qt::QueuedConnection,
                                          m_proRadioIambic, m_proRadioReversed);
            QMetaObject::invokeMethod(m_proConsole, &HaliKeyProConsole::openForMidiPort, Qt::QueuedConnection,
                                      m_portName);
        }
        emit connected();
    });
    connect(m_worker, &HaliKeyWorkerBase::errorOccurred, this, [this](const QString &error) {
        qCWarning(lcCwHalikey) << "HalikeyDevice: Worker error -" << error;
        closePort();
        emit connectionError(error);
    });

    // Start worker when thread starts
    connect(m_workerThread, &QThread::started, m_worker, &HaliKeyWorkerBase::start);

    // Clean up worker when thread finishes
    connect(m_workerThread, &QThread::finished, m_worker, &QObject::deleteLater);

    m_workerThread->start();
    return true;
}

void HalikeyDevice::closePort() {
    // BEFORE the thread is stopped: a PTT edge posted from here on is dropped rather than queued.
    // A press delivered after disconnected() would key the transmitter with no release to follow it,
    // and ThreadShutdown::retire() may DISOWN a stuck thread rather than join it, so "the thread is
    // gone" is not something this can assume.
    m_pttAccepting.store(false, std::memory_order_release);

    // Disconnect worker signals FIRST — prevent stale queued events
    // from reaching slots after state reset
    if (m_proConsole) {
        disconnect(m_proConsole, nullptr, this, nullptr);
    }
    if (m_worker) {
        disconnect(m_worker, nullptr, this, nullptr);
        m_worker->stop();
        m_worker->prepareShutdown();
    }

    // The worker and pro console go with their thread (finished -> deleteLater), or stay on it if
    // the thread is disowned; their signals into this object were cut above either way.
    ThreadShutdown::retire(m_workerThread, QDeadlineTimer(kWorkerStopTimeout), lcCwHalikey());
    m_worker = nullptr;
    m_proConsole = nullptr;

    bool wasConnected = m_connected;
    bool wasProSync = m_proSerialSyncActive;
    m_connected = false;
    m_proSerialSyncActive = false;

    // Anything the worker published before it stopped is no longer about a port that exists. The
    // consumer is told the device went away instead, which releases the transmitter.
    bool stale = false;
    while (m_pttEdges.pop(stale)) {
    }

    if (wasProSync) {
        emit proSerialSyncActiveChanged(false);
    }
    if (wasConnected) {
        emit disconnected();
    }
}

void HalikeyDevice::setProSyncEnabled(bool enabled) {
    if (m_proSyncEnabled == enabled)
        return;
    m_proSyncEnabled = enabled;
    if (!m_proConsole || !m_connected)
        return;
    if (enabled) {
        if (m_proRadioWpm > 0)
            QMetaObject::invokeMethod(m_proConsole, &HaliKeyProConsole::setRadioWpm, Qt::QueuedConnection,
                                      m_proRadioWpm);
        if (m_proRadioPitchHz > 0)
            QMetaObject::invokeMethod(m_proConsole, &HaliKeyProConsole::setRadioPitch, Qt::QueuedConnection,
                                      m_proRadioPitchHz);
        if (m_hasProRadioPaddleParams)
            QMetaObject::invokeMethod(m_proConsole, &HaliKeyProConsole::setRadioPaddleParams, Qt::QueuedConnection,
                                      m_proRadioIambic, m_proRadioReversed);
        QMetaObject::invokeMethod(m_proConsole, &HaliKeyProConsole::openForMidiPort, Qt::QueuedConnection, m_portName);
    } else {
        QMetaObject::invokeMethod(m_proConsole, &HaliKeyProConsole::close, Qt::QueuedConnection);
    }
}

void HalikeyDevice::setProRadioWpm(int wpm) {
    if (wpm <= 0)
        return;
    m_proRadioWpm = wpm;
    if (m_proConsole)
        QMetaObject::invokeMethod(m_proConsole, &HaliKeyProConsole::setRadioWpm, Qt::QueuedConnection, wpm);
}

void HalikeyDevice::setProRadioPitch(int hz) {
    if (hz <= 0)
        return;
    m_proRadioPitchHz = hz;
    if (m_proConsole)
        QMetaObject::invokeMethod(m_proConsole, &HaliKeyProConsole::setRadioPitch, Qt::QueuedConnection, hz);
}

void HalikeyDevice::setProRadioPaddleParams(QChar iambicMode, bool reversed) {
    m_proRadioIambic = iambicMode;
    m_proRadioReversed = reversed;
    m_hasProRadioPaddleParams = true;
    if (m_proConsole)
        QMetaObject::invokeMethod(m_proConsole, &HaliKeyProConsole::setRadioPaddleParams, Qt::QueuedConnection,
                                  iambicMode, reversed);
}

bool HalikeyDevice::isConnected() const {
    return m_connected;
}

QString HalikeyDevice::portName() const {
    return m_portName;
}

QStringList HalikeyDevice::availablePorts() {
    QStringList ports;
    const auto portInfos = QSerialPortInfo::availablePorts();
    for (const QSerialPortInfo &info : portInfos) {
        ports.append(info.portName());
    }
    return ports;
}

QList<HaliKeyPortInfo> HalikeyDevice::availablePortsDetailed() {
    QList<HaliKeyPortInfo> ports;
    const auto portInfos = QSerialPortInfo::availablePorts();
    for (const QSerialPortInfo &info : portInfos) {
        HaliKeyPortInfo pi;
        pi.portName = info.portName();
        ports.append(pi);
    }
    return ports;
}

QStringList HalikeyDevice::availableMidiDevices() {
    // System virtual MIDI devices to exclude from the list
    static const QStringList excludedPrefixes = {"IAC Driver"};

    QStringList devices;
    try {
        RtMidiIn midi;
        unsigned int portCount = midi.getPortCount();
        for (unsigned int i = 0; i < portCount; i++) {
            QString name = QString::fromStdString(midi.getPortName(i));
            bool excluded = false;
            for (const QString &prefix : excludedPrefixes) {
                if (name.startsWith(prefix, Qt::CaseInsensitive)) {
                    excluded = true;
                    break;
                }
            }
            if (!excluded) {
                devices.append(name);
            }
        }
    } catch (RtMidiError &error) {
        qCWarning(lcCwHalikey) << "HalikeyDevice: MIDI enumeration failed:"
                               << QString::fromStdString(error.getMessage());
    }
    return devices;
}
