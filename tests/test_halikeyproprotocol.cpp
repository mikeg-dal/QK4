// SPDX-License-Identifier: GPL-3.0-or-later
//
// HaliKey Pro serial console protocol and bidirectional sync (src/hardware/halikey_pro_protocol.h):
// MIDI-to-serial port pairing, /dump /status /wpm parsing, command formatting, and loop-free
// radio <-> Speed knob WPM synchronization.

#include "hardware/halikey_pro_protocol.h"

#include <QtTest/QtTest>

class TestHaliKeyProProtocol : public QObject {
    Q_OBJECT

private slots:
    void extractDeviceIdAcrossPlatforms() {
        QCOMPARE(HaliKeyPro::extractDeviceId("HaliKey Pro-JJAY"), std::string("JJAY"));
        QCOMPARE(HaliKeyPro::extractDeviceId("HaliKey Pro-JJAY 1"), std::string("JJAY"));
        QCOMPARE(HaliKeyPro::extractDeviceId("HaliKey Pro-JJAY:HaliKey Pro-JJAY MIDI 1 20:0"), std::string("JJAY"));
        QCOMPARE(HaliKeyPro::extractDeviceId("HaliKey Pro_7K3Q"), std::string("7K3Q"));
        QCOMPARE(HaliKeyPro::extractDeviceId("halikey pro-ab12"), std::string("ab12"));
        QCOMPARE(HaliKeyPro::extractDeviceId("HaliKey MIDI-7K3Q"), std::string(""));
        QCOMPARE(HaliKeyPro::extractDeviceId("IAC Driver Bus 1"), std::string(""));
    }

    void matchSerialPortSelectsMatchingProAndIgnoresUnrelated() {
        HaliKeyPro::SerialPortCandidate unrelated;
        unrelated.portName = "cu.usbserial-FTDI";
        unrelated.hasVidPid = true;
        unrelated.vendorId = 0x0403;
        unrelated.productId = 0x6001;
        unrelated.serialNumber = "JJAY";

        HaliKeyPro::SerialPortCandidate otherPico;
        otherPico.portName = "cu.usbmodemPICO1";
        otherPico.hasVidPid = true;
        otherPico.vendorId = 0x2E8A;
        otherPico.productId = 0x000A; // not HaliKey Pro PID
        otherPico.serialNumber = "JJAY";

        HaliKeyPro::SerialPortCandidate proA;
        proA.portName = "cu.usbmodem7K3Q1";
        proA.hasVidPid = true;
        proA.vendorId = HaliKeyPro::kUsbVendorId;
        proA.productId = HaliKeyPro::kUsbProductId;
        proA.serialNumber = "7K3Q";

        HaliKeyPro::SerialPortCandidate proB;
        proB.portName = "cu.usbmodemJJAY1";
        proB.hasVidPid = true;
        proB.vendorId = HaliKeyPro::kUsbVendorId;
        proB.productId = HaliKeyPro::kUsbProductId;
        proB.serialNumber = "JJAY";

        const std::vector<HaliKeyPro::SerialPortCandidate> all{unrelated, otherPico, proA, proB};
        QCOMPARE(HaliKeyPro::matchSerialPort("HaliKey Pro-JJAY", all), std::string("cu.usbmodemJJAY1"));
        QCOMPARE(HaliKeyPro::matchSerialPort("HaliKey Pro-7K3Q 2", all), std::string("cu.usbmodem7K3Q1"));

        // Two Pro devices and an unidentifiable MIDI name: refuse to guess.
        QCOMPARE(HaliKeyPro::matchSerialPort("MIDI Device", all), std::string(""));

        // Single Pro device with an unidentifiable MIDI name: uniquely matched.
        QCOMPARE(HaliKeyPro::matchSerialPort("MIDI Device", {unrelated, otherPico, proB}),
                 std::string("cu.usbmodemJJAY1"));

        // Never open an unrelated serial port when no Pro is present.
        QCOMPARE(HaliKeyPro::matchSerialPort("HaliKey Pro-JJAY", {unrelated, otherPico}), std::string(""));

        // Fallback to portName containing ID when serialNumber is empty.
        HaliKeyPro::SerialPortCandidate noSerial = proB;
        noSerial.serialNumber.clear();
        QCOMPARE(HaliKeyPro::matchSerialPort("HaliKey Pro-JJAY", {proA, noSerial}), std::string("cu.usbmodemJJAY1"));

        // macOS lists tty.* and cu.* for the same device: always prefer cu.* even if tty.* comes first,
        // and treat the pair as a single device for fallback matching.
        HaliKeyPro::SerialPortCandidate proBTty = proB;
        proBTty.portName = "tty.usbmodemJJAY1";
        QCOMPARE(HaliKeyPro::matchSerialPort("HaliKey Pro-JJAY", {proBTty, proB}), std::string("cu.usbmodemJJAY1"));
        QCOMPARE(HaliKeyPro::matchSerialPort("MIDI Device", {proBTty, proB}), std::string("cu.usbmodemJJAY1"));
    }

    void formatCommandsClampAndPreserveFarnsworth() {
        QCOMPARE(HaliKeyPro::formatWpm(25), std::string("/wpm 25\r\n"));
        QCOMPARE(HaliKeyPro::formatWpm(2), std::string("/wpm 5\r\n"));
        QCOMPARE(HaliKeyPro::formatWpm(90), std::string("/wpm 60\r\n"));
        // Normal (non-Farnsworth) stays single-argument.
        QCOMPARE(HaliKeyPro::formatWpm(24, 35.0, 35.0), std::string("/wpm 24\r\n"));
        // Farnsworth ratio (30 char / 15 word = 0.5) scales proportionally to 20 / 10.
        QCOMPARE(HaliKeyPro::formatWpm(20, 30.0, 15.0), std::string("/wpm 20 10\r\n"));

        QCOMPARE(HaliKeyPro::formatTone(600), std::string("/tone 600\r\n"));
        QCOMPARE(HaliKeyPro::formatTone(5), std::string("/tone 10\r\n"));
        QCOMPARE(HaliKeyPro::formatTone(9000), std::string("/tone 4000\r\n"));

        QCOMPARE(HaliKeyPro::formatMode('A'), std::string("/mode a\r\n"));
        QCOMPARE(HaliKeyPro::formatMode('B'), std::string("/mode b\r\n"));
        QCOMPARE(HaliKeyPro::formatSwap(true), std::string("/swap on\r\n"));
        QCOMPARE(HaliKeyPro::formatSwap(false), std::string("/swap off\r\n"));
    }

    void parseRealFirmwareDumpStatusAndWpm() {
        HaliKeyPro::DeviceSnapshot snap;
        HaliKeyPro::parseStatusLine("product=pro", snap);
        HaliKeyPro::parseStatusLine("mode=Iambic B", snap);
        QVERIFY(snap.isPro);
        QCOMPARE(snap.mode, HaliKeyPro::Mode::IambicB);

        QVERIFY(!HaliKeyPro::parseDumpLine("/mode a", snap));
        QVERIFY(!HaliKeyPro::parseDumpLine("/wpm 35 35", snap));
        QVERIFY(!HaliKeyPro::parseDumpLine("/tone 450", snap));
        QVERIFY(!HaliKeyPro::parseDumpLine("/sidetone on", snap));
        QVERIFY(!HaliKeyPro::parseDumpLine("/swap off", snap));
        QVERIFY(HaliKeyPro::parseDumpLine("/save", snap));

        QCOMPARE(snap.mode, HaliKeyPro::Mode::IambicA);
        QCOMPARE(snap.charWpm, 35);
        QCOMPARE(snap.wordWpm, 35.0);
        QCOMPARE(snap.toneHz, 450);
        QVERIFY(snap.sidetoneEnabled.has_value());
        QCOMPARE(*snap.sidetoneEnabled, true);
        QVERIFY(snap.swapPaddles.has_value());
        QCOMPARE(*snap.swapPaddles, false);

        const auto parsed = HaliKeyPro::parseWpmLine("Speed: character 28.0 wpm, word 18.5 wpm");
        QVERIFY(parsed.has_value());
        QCOMPARE(parsed->first, 28.0);
        QCOMPARE(parsed->second, 18.5);
        QVERIFY(!HaliKeyPro::parseWpmLine("Mode: Iambic B").has_value());
    }

    void syncStateMirrorsRadioOnConnectWithoutRedundantWrites() {
        HaliKeyPro::SyncState sync;
        sync.setRadioWpm(22);
        sync.setRadioPitch(600);
        sync.setRadioPaddleParams('B', true);

        HaliKeyPro::DeviceSnapshot snap;
        snap.mode = HaliKeyPro::Mode::IambicB;
        snap.charWpm = 35;
        snap.wordWpm = 35.0;
        snap.toneHz = 600; // already matches
        snap.swapPaddles = false;

        const auto cmds = sync.onInitialDumpComplete(snap);
        QCOMPARE(cmds, (std::vector<std::string>{"/wpm 22\r\n", "/swap on\r\n"}));
    }

    void syncStatePreservesStraightKeyAndSoftwareKeyerModes() {
        HaliKeyPro::SyncState sync;
        sync.setRadioWpm(20);
        sync.setRadioPaddleParams('A', true);

        HaliKeyPro::DeviceSnapshot snap;
        snap.mode = HaliKeyPro::Mode::StraightKey;
        snap.charWpm = 20;
        snap.wordWpm = 20.0;
        snap.swapPaddles = false;

        // Straight Key mode must not be overwritten with /mode a or /swap on.
        QVERIFY(sync.onInitialDumpComplete(snap).empty());
        QVERIFY(sync.onRadioPaddleParamsChanged('B', false).empty());
    }

    void syncStateHandlesBidirectionalWpmWithoutEchoLoops() {
        HaliKeyPro::SyncState sync;
        sync.setRadioWpm(25);

        HaliKeyPro::DeviceSnapshot snap;
        snap.mode = HaliKeyPro::Mode::IambicB;
        snap.charWpm = 25;
        snap.wordWpm = 25.0;
        QVERIFY(sync.onInitialDumpComplete(snap).empty());

        // Radio moves to 28 WPM -> sends /wpm 28.
        const auto cmd = sync.onRadioWpmChanged(28);
        QVERIFY(cmd.has_value());
        QCOMPARE(*cmd, std::string("/wpm 28\r\n"));

        // A stale in-flight poll still reports 25 -> must NOT bounce 25 back to K4.
        QVERIFY(!sync.onDeviceWpmPolled(25.0, 25.0).has_value());
        // Next poll confirms 28 -> pending write cleared, no bounce back to K4.
        QVERIFY(!sync.onDeviceWpmPolled(28.0, 28.0).has_value());

        // Operator turns the physical Speed knob to 19 WPM -> reports 19 for K4 KS.
        const auto knobWpm = sync.onDeviceWpmPolled(19.0, 19.0);
        QVERIFY(knobWpm.has_value());
        QCOMPARE(*knobWpm, 19);

        // K4 echoes KS019 back -> already at 19, no redundant /wpm write.
        QVERIFY(!sync.onRadioWpmChanged(19).has_value());

        // Subsequent idle poll still at 19 -> no duplicate signal.
        QVERIFY(!sync.onDeviceWpmPolled(19.0, 19.0).has_value());
    }

    void syncStateAdoptsKnobMoveIfPendingWriteNeverConfirms() {
        HaliKeyPro::SyncState sync;
        sync.setRadioWpm(20);
        HaliKeyPro::DeviceSnapshot snap;
        snap.mode = HaliKeyPro::Mode::IambicB;
        snap.charWpm = 20;
        snap.wordWpm = 20.0;
        sync.onInitialDumpComplete(snap);

        QVERIFY(sync.onRadioWpmChanged(26).has_value());
        // Operator turns knob to 15 right after; grace polls expire, then 15 is adopted.
        for (int i = 0; i < HaliKeyPro::SyncState::kPendingPollGrace; ++i)
            QVERIFY(!sync.onDeviceWpmPolled(15.0, 15.0).has_value());
        const auto adopted = sync.onDeviceWpmPolled(15.0, 15.0);
        QVERIFY(adopted.has_value());
        QCOMPARE(*adopted, 15);
    }

    void syncStateDoesNotFightSubFloorKnobSpeeds() {
        HaliKeyPro::SyncState sync;
        sync.setRadioWpm(20);
        HaliKeyPro::DeviceSnapshot snap;
        snap.mode = HaliKeyPro::Mode::IambicB;
        snap.charWpm = 20;
        snap.wordWpm = 20.0;
        QVERIFY(sync.onInitialDumpComplete(snap).empty());

        // Operator turns Pro Speed knob to 6 WPM (below K4's 8 WPM floor):
        // K4 is updated to its 8 WPM floor, and the resulting K4 echo must NOT push /wpm 8 back.
        const auto toRadio = sync.onDeviceWpmPolled(6.0, 6.0);
        QVERIFY(toRadio.has_value());
        QCOMPARE(*toRadio, 8);
        QCOMPARE(sync.device().charWpm, 6);
        QVERIFY(!sync.onRadioWpmChanged(8).has_value());
        QCOMPARE(sync.device().charWpm, 6);

        // Further knob movement below the K4 floor (6 -> 5 -> 7) leaves the K4 at 8 without
        // redundant updates and keeps tracking the Pro's true speed.
        QVERIFY(!sync.onDeviceWpmPolled(5.0, 5.0).has_value());
        QCOMPARE(sync.device().charWpm, 5);
        QVERIFY(!sync.onDeviceWpmPolled(7.0, 7.0).has_value());
        QCOMPARE(sync.device().charWpm, 7);

        // Turning the knob back above the floor (7 -> 9) resumes updating the K4.
        const auto aboveFloor = sync.onDeviceWpmPolled(9.0, 9.0);
        QVERIFY(aboveFloor.has_value());
        QCOMPARE(*aboveFloor, 9);
        QVERIFY(!sync.onRadioWpmChanged(9).has_value());

        // Returning to 6 WPM, then explicitly raising the K4 to 12 WPM pushes /wpm 12 to the Pro.
        QCOMPARE(sync.onDeviceWpmPolled(6.0, 6.0), std::optional<int>(8));
        QVERIFY(!sync.onRadioWpmChanged(8).has_value());
        QCOMPARE(sync.onRadioWpmChanged(12), std::optional<std::string>("/wpm 12\r\n"));
        QCOMPARE(sync.device().charWpm, 12);

        // Moving the K4 down to 8 WPM while the Pro is above the floor still pushes /wpm 8.
        QCOMPARE(sync.onRadioWpmChanged(8), std::optional<std::string>("/wpm 8\r\n"));
        QCOMPARE(sync.device().charWpm, 8);
    }

    void syncStatePreservesSubFloorSpeedOnInitialConnectAndPendingGrace() {
        // K4 at floor (8 WPM) + Pro already at 6 WPM on connect: leave Pro at 6 WPM.
        {
            HaliKeyPro::SyncState sync;
            sync.setRadioWpm(8);
            HaliKeyPro::DeviceSnapshot snap;
            snap.mode = HaliKeyPro::Mode::IambicB;
            snap.charWpm = 6;
            snap.wordWpm = 6.0;
            QVERIFY(sync.onInitialDumpComplete(snap).empty());
            QCOMPARE(sync.device().charWpm, 6);
        }

        // K4 at floor (8 WPM) + Pro above floor (25 WPM) on connect: still mirror 8 WPM.
        {
            HaliKeyPro::SyncState sync;
            sync.setRadioWpm(8);
            HaliKeyPro::DeviceSnapshot snap;
            snap.mode = HaliKeyPro::Mode::IambicB;
            snap.charWpm = 25;
            snap.wordWpm = 25.0;
            QCOMPARE(sync.onInitialDumpComplete(snap), (std::vector<std::string>{"/wpm 8\r\n"}));
        }

        // Pending radio write (20 -> 26) overridden by knob turn to 6 WPM during grace window.
        {
            HaliKeyPro::SyncState sync;
            sync.setRadioWpm(20);
            HaliKeyPro::DeviceSnapshot snap;
            snap.mode = HaliKeyPro::Mode::IambicB;
            snap.charWpm = 20;
            snap.wordWpm = 20.0;
            sync.onInitialDumpComplete(snap);

            QVERIFY(sync.onRadioWpmChanged(26).has_value());
            for (int i = 0; i < HaliKeyPro::SyncState::kPendingPollGrace; ++i)
                QVERIFY(!sync.onDeviceWpmPolled(6.0, 6.0).has_value());
            QCOMPARE(sync.onDeviceWpmPolled(6.0, 6.0), std::optional<int>(8));
            QCOMPARE(sync.device().charWpm, 6);
            QVERIFY(!sync.onRadioWpmChanged(8).has_value());
        }
    }
};

QTEST_GUILESS_MAIN(TestHaliKeyProProtocol)
#include "test_halikeyproprotocol.moc"
