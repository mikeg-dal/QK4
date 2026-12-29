// SPDX-License-Identifier: GPL-3.0-or-later

#include "hardware/halikeyproconsole.h"
#include "logging/logcategories.h"
#include "utils/radioutils.h"

#include <QSerialPortInfo>
#include <chrono>

namespace {
constexpr int kPollIntervalMs = 350;
constexpr int kWriteDebounceMs = 120;
constexpr int kDumpTimeoutMs = 1200;
constexpr std::int64_t kKeyingIdleMarginNs = 500LL * 1000LL * 1000LL;
constexpr int kMaxPollStallTicks = 3;

std::int64_t steadyNowNs() noexcept {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
} // namespace

HaliKeyProConsole::HaliKeyProConsole(std::shared_ptr<std::atomic<std::int64_t>> lastKeyingActivityNs, QObject *parent)
    : QObject(parent), m_lastKeyingActivityNs(std::move(lastKeyingActivityNs)) {
    m_sync.setRadioMinWpm(RadioUtils::KEYER_WPM_MIN);
}

HaliKeyProConsole::~HaliKeyProConsole() {
    close();
}

void HaliKeyProConsole::openForMidiPort(const QString &midiPortName) {
    close();

    std::vector<HaliKeyPro::SerialPortCandidate> candidates;
    const auto infos = QSerialPortInfo::availablePorts();
    candidates.reserve(static_cast<std::size_t>(infos.size()));
    for (const QSerialPortInfo &info : infos) {
        HaliKeyPro::SerialPortCandidate c;
        c.portName = info.portName().toStdString();
        c.hasVidPid = info.hasVendorIdentifier() && info.hasProductIdentifier();
        if (c.hasVidPid) {
            c.vendorId = info.vendorIdentifier();
            c.productId = info.productIdentifier();
        }
        c.serialNumber = info.serialNumber().toStdString();
        c.description = info.description().toStdString();
        c.manufacturer = info.manufacturer().toStdString();
        candidates.push_back(std::move(c));
    }

    const std::string matched = HaliKeyPro::matchSerialPort(midiPortName.toStdString(), candidates);
    if (matched.empty()) {
        qCInfo(lcCwHalikey) << "HaliKeyProConsole: no matching USB serial port found for" << midiPortName
                            << "— continuing in MIDI-only mode";
        setActive(false);
        return;
    }

    m_port = new QSerialPort(QString::fromStdString(matched), this);
    m_port->setBaudRate(QSerialPort::Baud115200);
    m_port->setDataBits(QSerialPort::Data8);
    m_port->setParity(QSerialPort::NoParity);
    m_port->setStopBits(QSerialPort::OneStop);
    m_port->setFlowControl(QSerialPort::NoFlowControl);

    if (!m_port->open(QIODevice::ReadWrite)) {
        qCWarning(lcCwHalikey) << "HaliKeyProConsole: could not open" << QString::fromStdString(matched) << ":"
                               << m_port->errorString() << "— continuing in MIDI-only mode";
        delete m_port;
        m_port = nullptr;
        setActive(false);
        return;
    }

    // WHY DTR high: RP2350 TinyUSB CDC suppresses serial TX until the host asserts DTR.
    m_port->setDataTerminalReady(true);

    connect(m_port, &QSerialPort::readyRead, this, &HaliKeyProConsole::onReadyRead);
    connect(m_port, &QSerialPort::errorOccurred, this, &HaliKeyProConsole::onSerialError);

    m_pollTimer = new QTimer(this);
    m_pollTimer->setInterval(kPollIntervalMs);
    connect(m_pollTimer, &QTimer::timeout, this, &HaliKeyProConsole::onPollTick);

    m_writeDebounceTimer = new QTimer(this);
    m_writeDebounceTimer->setSingleShot(true);
    m_writeDebounceTimer->setInterval(kWriteDebounceMs);
    connect(m_writeDebounceTimer, &QTimer::timeout, this, &HaliKeyProConsole::onWriteDebounceTimeout);

    m_dumpTimeoutTimer = new QTimer(this);
    m_dumpTimeoutTimer->setSingleShot(true);
    m_dumpTimeoutTimer->setInterval(kDumpTimeoutMs);
    connect(m_dumpTimeoutTimer, &QTimer::timeout, this, &HaliKeyProConsole::onDumpTimeout);

    m_readBuffer.clear();
    m_pendingWrites.clear();
    m_sync.reset();
    m_dumpSnap = {};
    m_readingDump = true;
    m_wpmPollInFlight = false;
    m_wpmPollStallTicks = 0;

    qCInfo(lcCwHalikey) << "HaliKeyProConsole: opened serial sync on" << QString::fromStdString(matched) << "for"
                        << midiPortName;
    setActive(true);

    m_port->write("/status\r\n/dump\r\n");
    m_dumpTimeoutTimer->start();
}

void HaliKeyProConsole::close() {
    if (m_pollTimer) {
        m_pollTimer->stop();
        delete m_pollTimer;
        m_pollTimer = nullptr;
    }
    if (m_writeDebounceTimer) {
        m_writeDebounceTimer->stop();
        delete m_writeDebounceTimer;
        m_writeDebounceTimer = nullptr;
    }
    if (m_dumpTimeoutTimer) {
        m_dumpTimeoutTimer->stop();
        delete m_dumpTimeoutTimer;
        m_dumpTimeoutTimer = nullptr;
    }
    if (m_port) {
        disconnect(m_port, nullptr, this, nullptr);
        if (m_port->isOpen())
            m_port->close();
        delete m_port;
        m_port = nullptr;
    }
    m_readBuffer.clear();
    m_pendingWrites.clear();
    m_readingDump = false;
    m_wpmPollInFlight = false;
    m_wpmPollStallTicks = 0;
    m_debouncedRadioWpm = 0;
    m_debouncedRadioPitchHz = 0;
    m_sync.reset();
    setActive(false);
}

void HaliKeyProConsole::setRadioWpm(int wpm) {
    if (wpm <= 0)
        return;
    if (!m_port || !m_sync.isDumpLoaded()) {
        m_sync.setRadioWpm(wpm);
        return;
    }
    m_debouncedRadioWpm = wpm;
    if (m_writeDebounceTimer)
        m_writeDebounceTimer->start();
}

void HaliKeyProConsole::setRadioPitch(int hz) {
    if (hz <= 0)
        return;
    if (!m_port || !m_sync.isDumpLoaded()) {
        m_sync.setRadioPitch(hz);
        return;
    }
    m_debouncedRadioPitchHz = hz;
    if (m_writeDebounceTimer)
        m_writeDebounceTimer->start();
}

void HaliKeyProConsole::setRadioPaddleParams(QChar iambicMode, bool reversed) {
    const char mode = iambicMode.toLatin1();
    if (!m_port || !m_sync.isDumpLoaded()) {
        m_sync.setRadioPaddleParams(mode, reversed);
        return;
    }
    auto cmds = m_sync.onRadioPaddleParamsChanged(mode, reversed);
    for (auto &cmd : cmds)
        enqueueCommand(std::move(cmd));
    flushPendingCommands();
}

void HaliKeyProConsole::onWriteDebounceTimeout() {
    if (!m_port || !m_sync.isDumpLoaded())
        return;
    bool queued = false;
    if (m_debouncedRadioWpm > 0) {
        const int wpm = m_debouncedRadioWpm;
        m_debouncedRadioWpm = 0;
        if (auto cmd = m_sync.onRadioWpmChanged(wpm)) {
            enqueueCommand(std::move(*cmd));
            queued = true;
        }
    }
    if (m_debouncedRadioPitchHz > 0) {
        const int hz = m_debouncedRadioPitchHz;
        m_debouncedRadioPitchHz = 0;
        if (auto cmd = m_sync.onRadioPitchChanged(hz)) {
            enqueueCommand(std::move(*cmd));
            queued = true;
        }
    }
    if (queued)
        flushPendingCommands();
}

void HaliKeyProConsole::onDumpTimeout() {
    if (m_readingDump) {
        qCDebug(lcCwHalikey) << "HaliKeyProConsole: initial /dump timed out — proceeding with partial state";
        finishDump();
    }
}

void HaliKeyProConsole::onReadyRead() {
    if (!m_port)
        return;
    m_readBuffer.append(m_port->readAll());
    int nl = -1;
    while ((nl = m_readBuffer.indexOf('\n')) >= 0) {
        QByteArray line = m_readBuffer.left(nl);
        m_readBuffer.remove(0, nl + 1);
        if (!line.isEmpty() && line.endsWith('\r'))
            line.chop(1);
        processLine(line);
    }
}

void HaliKeyProConsole::processLine(const QByteArray &line) {
    const std::string_view sv(line.constData(), static_cast<std::size_t>(line.size()));
    if (m_readingDump) {
        HaliKeyPro::parseStatusLine(sv, m_dumpSnap);
        if (HaliKeyPro::parseDumpLine(sv, m_dumpSnap))
            finishDump();
        return;
    }

    if (const auto wpmPair = HaliKeyPro::parseWpmLine(sv)) {
        m_wpmPollInFlight = false;
        m_wpmPollStallTicks = 0;
        if (const auto updated = m_sync.onDeviceWpmPolled(wpmPair->first, wpmPair->second))
            emit deviceWpmChanged(*updated);
    }
}

void HaliKeyProConsole::finishDump() {
    m_readingDump = false;
    if (m_dumpTimeoutTimer)
        m_dumpTimeoutTimer->stop();
    if (m_dumpSnap.mode == HaliKeyPro::Mode::SoftwareKeyer) {
        qCWarning(lcCwHalikey) << "HaliKeyProConsole: device is in Software Keyer mode (notes 20/21); switch the "
                                  "HaliKey Pro to Iambic A, Iambic B, or Straight Key for note 30 hardware keying, "
                                  "or select HaliKey MIDI in QK4";
    }
    auto cmds = m_sync.onInitialDumpComplete(m_dumpSnap);
    for (auto &cmd : cmds)
        enqueueCommand(std::move(cmd));
    flushPendingCommands();
    if (m_pollTimer)
        m_pollTimer->start();
}

void HaliKeyProConsole::onPollTick() {
    if (!m_port || !m_port->isOpen() || !m_sync.isDumpLoaded())
        return;
    if (!isKeyingIdle())
        return;
    if (!m_pendingWrites.empty()) {
        flushPendingCommands();
        return;
    }
    if (m_writeDebounceTimer && m_writeDebounceTimer->isActive())
        return;
    if (m_wpmPollInFlight) {
        if (++m_wpmPollStallTicks < kMaxPollStallTicks)
            return;
        m_wpmPollInFlight = false;
        m_wpmPollStallTicks = 0;
    }
    m_wpmPollInFlight = true;
    m_wpmPollStallTicks = 0;
    m_port->write("/wpm\r\n");
}

void HaliKeyProConsole::onSerialError(QSerialPort::SerialPortError error) {
    if (error == QSerialPort::NoError || error == QSerialPort::TimeoutError)
        return;
    qCWarning(lcCwHalikey) << "HaliKeyProConsole: serial error (" << error << ") — falling back to MIDI-only";
    close();
}

void HaliKeyProConsole::enqueueCommand(std::string cmd) {
    m_pendingWrites.push_back(std::move(cmd));
}

void HaliKeyProConsole::flushPendingCommands() {
    if (!m_port || !m_port->isOpen() || m_pendingWrites.empty() || !isKeyingIdle())
        return;
    for (const std::string &cmd : m_pendingWrites)
        m_port->write(cmd.data(), static_cast<qint64>(cmd.size()));
    m_pendingWrites.clear();
}

bool HaliKeyProConsole::isKeyingIdle() const {
    if (!m_lastKeyingActivityNs)
        return true;
    const std::int64_t last = m_lastKeyingActivityNs->load(std::memory_order_acquire);
    if (last == 0)
        return true;
    return (steadyNowNs() - last) >= kKeyingIdleMarginNs;
}

void HaliKeyProConsole::setActive(bool active) {
    if (m_active != active) {
        m_active = active;
        emit serialSyncActiveChanged(active);
    }
}
