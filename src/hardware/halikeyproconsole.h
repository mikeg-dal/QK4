// SPDX-License-Identifier: GPL-3.0-or-later
//
// USB serial console companion for HaliKey Pro. Runs on HalikeyDevice's normal-priority worker
// thread (never on RtMidi's real-time thread). Mirrors K4 WPM, CW pitch, and Iambic A/B + paddle
// orientation onto HaliKey Pro, and polls /wpm while idle so Speed knob turns update the K4.

#ifndef HALIKEYPROCONSOLE_H
#define HALIKEYPROCONSOLE_H

#include "hardware/halikey_pro_protocol.h"
#include "utils/rtsan.h"

#include <QByteArray>
#include <QObject>
#include <QSerialPort>
#include <QString>
#include <QTimer>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class HaliKeyProConsole : public QObject {
    Q_OBJECT

public:
    explicit HaliKeyProConsole(std::shared_ptr<std::atomic<std::int64_t>> lastKeyingActivityNs,
                               QObject *parent = nullptr);
    ~HaliKeyProConsole() override;

public slots:
    void openForMidiPort(const QString &midiPortName);
    void close();
    void setRadioWpm(int wpm);
    void setRadioPitch(int hz);
    void setRadioPaddleParams(QChar iambicMode, bool reversed);

signals:
    void deviceWpmChanged(int wpm);
    void serialSyncActiveChanged(bool active);

private slots:
    void onReadyRead();
    void onSerialError(QSerialPort::SerialPortError error);
    void onPollTick();
    void onWriteDebounceTimeout();
    void onDumpTimeout();

private:
    void enqueueCommand(std::string cmd);
    void flushPendingCommands();
    bool isKeyingIdle() const;
    void processLine(const QByteArray &line);
    void finishDump();
    void setActive(bool active);

    QSerialPort *m_port = nullptr;
    QTimer *m_pollTimer = nullptr;
    QTimer *m_writeDebounceTimer = nullptr;
    QTimer *m_dumpTimeoutTimer = nullptr;
    QByteArray m_readBuffer;

    HaliKeyPro::SyncState m_sync;
    HaliKeyPro::DeviceSnapshot m_dumpSnap;
    bool m_readingDump = false;
    bool m_wpmPollInFlight = false;
    int m_wpmPollStallTicks = 0;
    bool m_active = false;
    int m_debouncedRadioWpm = 0;
    int m_debouncedRadioPitchHz = 0;
    std::vector<std::string> m_pendingWrites;
    std::shared_ptr<std::atomic<std::int64_t>> m_lastKeyingActivityNs;
};

#endif // HALIKEYPROCONSOLE_H
