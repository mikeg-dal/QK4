#include "devicepttcontroller.h"

#include "connectioncontroller.h"
#include "hardware/halikeydevice.h"
#include "models/radiostate.h"
#include "settings/radiosettings.h"
#include "transmitcontroller.h"

namespace {
bool isVoice(RadioState::Mode mode) {
    return mode == RadioState::USB || mode == RadioState::LSB || mode == RadioState::AM || mode == RadioState::FM;
}
} // namespace

DevicePttController::DevicePttController(RadioState *radioState, ConnectionController *connection,
                                         HalikeyDevice *halikey, TransmitController *transmit, QObject *parent)
    : QObject(parent), m_radioState(radioState), m_halikey(halikey), m_transmit(transmit) {
    connect(halikey, &HalikeyDevice::pttContactChanged, this,
            [this](bool pressed) { apply(m_gate.jack(pressed, allowed())); });

    // A closed port reports no release of its own.
    connect(halikey, &HalikeyDevice::disconnected, this, [this]() { apply(m_gate.jack(false, false)); });
    // A port that just opened may have its switch already closed; nothing keys until a fresh press.
    connect(halikey, &HalikeyDevice::connected, this, &DevicePttController::recheck);

    // TransmitController releases everything itself on a disconnect; this keeps the gate in step so
    // a switch still held does not look like it is still holding the transmitter.
    connect(connection, &ConnectionController::connectionStateChanged, this, [this](TcpClient::ConnectionState state) {
        if (state != TcpClient::Connected)
            apply(m_gate.jack(false, false));
    });

    connect(radioState, &RadioState::modeChanged, this, &DevicePttController::recheck);
    connect(radioState, &RadioState::modeBChanged, this, &DevicePttController::recheck);
    connect(radioState, &RadioState::splitChanged, this, &DevicePttController::recheck);
    connect(RadioSettings::instance(), &RadioSettings::halikeyPttChanged, this, &DevicePttController::recheck);
    connect(RadioSettings::instance(), &RadioSettings::halikeyDeviceTypeChanged, this, &DevicePttController::recheck);
    recheck();
}

void DevicePttController::recheck() {
    const bool isAllowed = allowed();
    // WHY the device is told: reporting a contact costs a push and a wake-up on a real-time thread,
    // and in CW, or with the option off, it must cost nothing at all.
    if (m_halikey)
        m_halikey->setPttContactWanted(isAllowed);
    apply(m_gate.allowedChanged(isAllowed));
}

bool DevicePttController::allowed() const {
    PttGate::Inputs in;
    in.enabled = RadioSettings::instance()->halikeyPtt();
    in.deviceSupports = m_halikey && m_halikey->supportsPttContact();
    const RadioState::Mode modeA = m_radioState->mode();
    in.keyerLive = modeA == RadioState::CW || modeA == RadioState::CW_R;
    in.txVfoIsVoice = isVoice(m_radioState->splitEnabled() ? m_radioState->modeB() : modeA);
    return PttGate::allowed(in);
}

void DevicePttController::apply(PttGate::Action action) {
    // engage() refuses when disconnected or another local source holds the transmitter, and
    // release() ignores a caller that does not hold it, so neither needs checking here.
    if (action == PttGate::Action::Engage)
        m_transmit->engage(TransmitOwner::Owner::DevicePtt, TransmitOwner::Route::StreamedFromHere);
    else if (action == PttGate::Action::Release)
        m_transmit->release(TransmitOwner::Owner::DevicePtt);
}
