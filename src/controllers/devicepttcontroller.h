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
// The CW interface's own contact keys the transmitter while held, in voice modes, streaming QK4's
// Audio Input exactly as the on-screen PTT button does. Asked for in #208 by the device's own
// maker. Off by default.
//
// His rule, and the reason this works on both transports: one contact means CW in CW and PTT in a
// voice mode, and the receiving software decides which. On MIDI he sends note 31 alongside the
// lever's note 20. On the serial device there is only CTS, shared by the pedal and the dit lever —
// the sharing that made `10700c1` withdraw footswitch PTT. Under this rule it is not an ambiguity:
// in a voice mode the keyer is inhibited (hardware/cwgate.h), so a CTS closure has no CW meaning
// left to be confused with. The device answers `supportsPttContact()`; this class does not know
// about transports.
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
