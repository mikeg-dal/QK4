// SPDX-License-Identifier: GPL-3.0-or-later
//
// PttGate: when a CW interface's PTT contact may key the transmitter. The dangerous direction is a
// press the operator did not make — a switch already held when keying becomes allowed must not
// transmit — and the direction that must never fail is the release.

#include "hardware/pttgate.h"

#include <QtTest/QtTest>

using Action = PttGate::Action;

class TestPttGate : public QObject {
    Q_OBJECT

private slots:
    // Every combination of the four inputs, against the rule stated independently.
    void allowedSweep() {
        for (int bits = 0; bits < 16; ++bits) {
            PttGate::Inputs in;
            in.enabled = bits & 1;
            in.deviceSupports = bits & 2;
            in.txVfoIsVoice = bits & 4;
            in.keyerLive = bits & 8;
            const bool expected = in.enabled && in.deviceSupports && in.txVfoIsVoice && !in.keyerLive;
            QCOMPARE(PttGate::allowed(in), expected);
        }
    }

    // Off by default: a fresh install transmits from nothing.
    void defaultsAllowNothing() { QVERIFY(!PttGate::allowed({})); }

    // The option off, or a device without its own PTT contact, is refused however the radio is set.
    void optionAndDeviceAreBothRequired() {
        PttGate::Inputs in;
        in.txVfoIsVoice = true;
        in.deviceSupports = true;
        QVERIFY(!PttGate::allowed(in)); // option off
        in.enabled = true;
        in.deviceSupports = false;
        QVERIFY(!PttGate::allowed(in)); // device has no PTT contact
        in.deviceSupports = true;
        QVERIFY(PttGate::allowed(in));
    }

    // In split with the transmit VFO in voice but VFO A in CW, one contact would be both a straight
    // key and a microphone switch. Refused.
    void keyerLiveRefusesEvenWithAVoiceTxVfo() {
        PttGate::Inputs in;
        in.enabled = true;
        in.deviceSupports = true;
        in.txVfoIsVoice = true;
        in.keyerLive = true;
        QVERIFY(!PttGate::allowed(in));
    }

    void pressAndRelease() {
        PttGate::Gate gate;
        QCOMPARE(gate.jack(true, true), Action::Engage);
        QVERIFY(gate.holding());
        QCOMPARE(gate.jack(false, true), Action::Release);
        QVERIFY(!gate.holding());
        QCOMPARE(gate.jack(false, true), Action::None); // already released
    }

    void pressWhileNotAllowedDoesNothing() {
        PttGate::Gate gate;
        QCOMPARE(gate.jack(true, false), Action::None);
        QCOMPARE(gate.jack(false, false), Action::None);
        QVERIFY(!gate.holding());
    }

    // The case that keeps a footswitch left closed, or a switch still held as the operator leaves
    // CW, from transmitting on its own. Only a fresh press keys.
    void heldIntoAllowedDoesNotKey() {
        PttGate::Gate gate;
        QCOMPARE(gate.jack(true, false), Action::None);
        QCOMPARE(gate.allowedChanged(true), Action::None);
        QCOMPARE(gate.jack(false, true), Action::None);
        QCOMPARE(gate.jack(true, true), Action::Engage);
    }

    // Leaving voice, turning the option off, or losing the radio while the switch is held: release
    // once, then nothing, and regaining permission does not re-key a switch still held.
    void losingPermissionReleasesAndStaysReleased() {
        PttGate::Gate gate;
        QCOMPARE(gate.jack(true, true), Action::Engage);
        QCOMPARE(gate.allowedChanged(false), Action::Release);
        QCOMPARE(gate.allowedChanged(false), Action::None);
        QCOMPARE(gate.allowedChanged(true), Action::None);
        QCOMPARE(gate.jack(false, true), Action::None);
        QCOMPARE(gate.jack(true, true), Action::Engage); // a fresh press, after a real release
    }

    void stayingAllowedKeepsHolding() {
        PttGate::Gate gate;
        QCOMPARE(gate.jack(true, true), Action::Engage);
        QCOMPARE(gate.allowedChanged(true), Action::None);
        QVERIFY(gate.holding());
        QCOMPARE(gate.jack(false, true), Action::Release);
    }

    // A release is never refused, whatever permission says. This is the one direction that must not
    // fail: the port closing while keyed is jack(false, false).
    void releaseIsNeverBlocked() {
        PttGate::Gate gate;
        QCOMPARE(gate.jack(true, true), Action::Engage);
        QCOMPARE(gate.jack(false, false), Action::Release);
        QVERIFY(!gate.holding());
    }

    // No sequence of inputs may leave the gate holding with nothing able to release it, and no
    // decision may be an Engage without a preceding real press. Swept over every short sequence.
    void noSequenceStrandsTheTransmitter() {
        // Each step is (pressed, allowed); 4 possibilities, swept to depth 5.
        for (int seq = 0; seq < 4 * 4 * 4 * 4 * 4; ++seq) {
            PttGate::Gate gate;
            bool held = false;
            int code = seq;
            for (int step = 0; step < 5; ++step) {
                const bool pressed = code & 1;
                const bool isAllowed = code & 2;
                code /= 4;
                const Action action = gate.jack(pressed, isAllowed);
                if (action == Action::Engage) {
                    QVERIFY2(pressed && isAllowed, "engaged without an allowed press");
                    QVERIFY2(!held, "engaged twice without a release");
                    held = true;
                } else if (action == Action::Release) {
                    QVERIFY2(held, "released without holding");
                    held = false;
                }
                QCOMPARE(gate.holding(), held);
            }
            // Whatever state the sequence left, an open switch always ends it.
            const Action last = gate.jack(false, false);
            QCOMPARE(last == Action::Release, held);
            QVERIFY(!gate.holding());
        }
    }
};

QTEST_GUILESS_MAIN(TestPttGate)
#include "test_pttgate.moc"
