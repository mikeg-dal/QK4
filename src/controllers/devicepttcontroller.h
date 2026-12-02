#ifndef DEVICEPTTCONTROLLER_H
#define DEVICEPTTCONTROLLER_H

#include "hardware/pttgate.h"

#include <QObject>
#include <QPointer>

class RadioState;
class ConnectionController;
class HalikeyDevice;
class TransmitController;

// =============================================================================
// DevicePttController — a PTT contact on a CW interface as push-to-talk
// =============================================================================
//
// The HaliKey MIDI's PTT input (MoMIDI note 31) keys the transmitter while held, in voice modes,
// streaming QK4's Audio Input exactly as the on-screen PTT button does. Asked for in #208 by the
// device's own maker. Off by default.
//
// WHY only the MIDI variant: on the V1.4 serial the foot pedal and the dit lever both drive CTS and
// cannot be told apart, which is why `10700c1` withdrew footswitch PTT and why it stays withdrawn
// there. Note 31 is a distinct note, so the ambiguity does not exist on MIDI. The device answers
// `supportsPttContact()`; this class does not know about transports.
//
// The rule is PttGate (hardware/pttgate.h) and nothing here repeats it. In particular keying is an
// EDGE: a switch already held when voice mode is entered, or when the option is turned on, does
// nothing until it is released and pressed again.
//
// Threading: main thread only. The contact itself is decoded on RtMidi's real-time thread, which may
// not emit a queued signal (CONVENTIONS Rule 16); HalikeyDevice publishes the edge lock-free and
// re-emits it here through ThreadWake, and discards anything still queued when the port closes.
//
// Released by: the switch opening, the HaliKey port closing (unplug, Disconnect, device-type change,
// quit), the option going off, a change away from a voice mode, and losing the radio. Esc releases
// it through TransmitController, and a switch still held does not key again.
// =============================================================================

class DevicePttController : public QObject {
    Q_OBJECT

public:
    DevicePttController(RadioState *radioState, ConnectionController *connection, HalikeyDevice *halikey,
                        TransmitController *transmit, QObject *parent = nullptr);

private:
    bool allowed() const;
    void recheck(); // after a mode, split, setting or device change
    void apply(PttGate::Action action);

    RadioState *m_radioState;
    // WHY a QPointer: owned by HardwareController, which is destroyed before this object.
    QPointer<HalikeyDevice> m_halikey;
    TransmitController *m_transmit;
    PttGate::Gate m_gate;
};

#endif // DEVICEPTTCONTROLLER_H
