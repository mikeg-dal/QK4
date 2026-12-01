// SPDX-License-Identifier: GPL-3.0-or-later
//
// When a PTT contact on a CW interface may key the transmitter, and when it must let go. Pure
// logic, so every order of switch, mode and setting change can be swept in a test without a device
// or a radio.
//
// WHY plain bools and not RadioState::Mode: this is hardware/, which depends on no model
// (hardware/cwgate.h takes four bools for the same reason, and CwController translates the mode in
// one line). Keeping it that way lets the test link this header alone.
//
// WHY a gate object and not a single predicate: keying is an EDGE, not a state. The transmitter
// must come up on a press made while keying is allowed and must not come up because keying became
// allowed while the switch was already held - a switch left closed on a footswitch, or still held
// when the operator leaves CW, would otherwise transmit with nobody touching it.

#ifndef PTTGATE_H
#define PTTGATE_H

namespace PttGate {

struct Inputs {
    bool enabled = false;        // the operator turned the option on
    bool deviceSupports = false; // this device has a PTT contact of its own
    bool txVfoIsVoice = false;   // the VFO that transmits (B in split) is in USB, LSB, AM or FM
    bool keyerLive = false;      // VFO A is in CW or CW-R, so QK4's keyer is following this interface
};

// WHY the keyer being live refuses PTT even when the transmit VFO is voice: in split with A in CW
// the same contact would be a straight key AND open the microphone.
inline bool allowed(const Inputs &in) {
    return in.enabled && in.deviceSupports && !in.keyerLive && in.txVfoIsVoice;
}

enum class Action { None, Engage, Release };

class Gate {
public:
    /// The switch closed or opened. Losing the device, or the port closing, is jack(false, false):
    /// a closed port reports no release of its own.
    Action jack(bool pressed, bool isAllowed) {
        if (!pressed)
            return release();
        if (!isAllowed || m_holding)
            return Action::None;
        m_holding = true;
        return Action::Engage;
    }

    /// The mode, split or a setting changed.
    Action allowedChanged(bool isAllowed) { return isAllowed ? Action::None : release(); }

    /// Whether this gate believes it is holding the transmitter. For assertions and tests.
    bool holding() const { return m_holding; }

private:
    // WHY a release is never refused and never conditional: every path out - the switch opening, the
    // port closing, the option going off, leaving voice, losing the radio - must be able to unkey.
    Action release() {
        if (!m_holding)
            return Action::None;
        m_holding = false;
        return Action::Release;
    }

    bool m_holding = false;
};

} // namespace PttGate

#endif // PTTGATE_H
