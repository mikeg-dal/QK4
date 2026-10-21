#ifndef CWCONTROLLER_H
#define CWCONTROLLER_H

#include <QObject>
#include <atomic>
#include <memory>

class RadioState;
class ConnectionController;
class PaddleKeyer;
class ForwardingLink;
class SidetoneGenerator;
class HalikeyDevice;
class KpodPlusDevice;

// =============================================================================
// CwController — CW keying orchestration
// =============================================================================
//
// Purpose
// -------
// Orchestration layer that wires the CW devices together. Owns no devices and no threads;
// HardwareController constructs and owns the HaliKey, KPOD+, PaddleKeyer (keyer thread, with its
// clock, link and sidetone scheduler) and SidetoneGenerator (sidetone thread). CwController
// takes them as injected pointers and wires the CW behaviour.
//
// The HaliKey keyer is PaddleKeyer, a port of K4-Companion's (docs/cw-keyer-port-plan.md). It
// sends timed KZD####/KZU####. Element timing travels in the command, so nothing on the path from
// the keyer thread to the socket can change what goes on the air. The KPOD+ runs its own keyer on
// the device and its KZ strings are forwarded untouched.
//
// Construction order
// ------------------
//     m_hardwareController = new HardwareController(rs, cc, this);
//     m_cwController = new CwController(rs, cc,
//         m_hardwareController->paddleKeyer(), m_hardwareController->keyerLink(),
//         m_hardwareController->sidetoneGenerator(), m_hardwareController->halikeyDevice(),
//         m_hardwareController->kpodPlusDevice(), this);
//
// Wiring
// ------
//   src                                   | dst                         | thread
//   --------------------------------------|-----------------------------|-----------------------------
//   PaddleKeyer → ForwardingLink          | TcpClient's KzEgress        | keyer → I/O (lock-free post)
//                                         |   (tagged software link)    |
//   HalikeyDevice::paddleChanged (V1.4)   | PaddleKeyer::paddleEvent    | runs ON the HaliKey worker
//   HalikeyDevice MIDI sink (MIDI/Pro)    | PaddleKeyer::midiMessage    | runs ON RtMidi's thread
//   HalikeyDevice Vail routed edges       | TcpClient (VailCatRouting)  | Vail worker → I/O (queued)
//                                         | SidetoneGenerator           | Vail worker → sidetone (queued)
//   RadioState keyer speed/KP/pitch/ML/KZL| keyer + sidetone + KPOD+    | main (+ CwMonitorMute on I/O)
//                                         |   + Vail + HaliKey Pro sync |
//   RadioState::modeChanged, radioReady,  | PaddleKeyer::setInhibited,  | main
//     disconnect, KPOD+ gate              |   KzEgress gate, Vail gate  |
//   RadioSettings halikey/*               | keyer mode, straight key,   | main
//                                         | dit memory, monitor mute,   |
//                                         | Vail sidetone, Pro sync     |
//   KpodPlusDevice EP02 reader            | TcpClient's KzEgress        | EP02 worker → I/O (lock-free)
//
// Inhibit
// -------
// The keyer keys nothing unless the radio is ready, the mode is CW or CW-R, and the KPOD+ does not
// own CW (CwGate::keyerInhibited); PaddleKeyer is additionally inhibited while Vail is selected.
// The sidetone's output stream is open only while, in addition, a HaliKey/Vail port is open and
// computer sidetone is wanted (CwGate::sidetoneStreamWanted, false for HaliKey Pro and for Vail's
// default buzzer mode), so nothing is pumped while idle (#92). Raising the inhibit releases
// whatever is keyed (an open straight-key KZD gets its KZU) and drops paddle events at the door.
// The keyer reads its paddles from time-stamped history, so a single release is all a gate needs.
//
// Threading invariants
// --------------------
//   1. The V1.4 line handler runs DirectConnection on the HaliKey worker, and the MIDI sink on
//      RtMidi's thread. Both stamp the edge on arrival; a queued hop would be timing error. The
//      Vail audio route captures its feedback generation on the emitting worker thread before
//      queuing to the sidetone thread, so a source switch cannot revive stale audio.
//   2. m_cachedIsV14, m_reversed, m_vailSelected, m_vailComputerSidetone and m_kpodPlusOwnsCw are
//      stored on the main thread (release) and loaded on those device/audio threads (acquire).
//   3. The keyer's commands reach TcpClient through ForwardingLink → KzEgress::softwareLink(), a
//      lock-free queue the I/O thread drains in order. FIFO per producer, so KZD/KZU stay in
//      order. The keyer thread is the only software-link producer: a release, inhibit or close
//      from the main thread posts a request to the keyer's queue and never sends KZ directly.
//      Monitor muting and restore deadlines (ML) are owned exclusively on the I/O thread by
//      CwMonitorMute so both software and Vail keying share one restore timer.
//   4. KPOD+ EP02 keyer data goes from the EP02 worker to the same KzEgress (Source::Kpod) and
//      bypasses software/Vail routing.
//   5. The destructor cuts the V1.4 line handler and Vail sidetone connection first (CONVENTIONS
//      Rule 11). That stops new calls only; an edge already in flight on a worker is ruled out by
//      shutdownDevices(), which stops all producers before audio and I/O are destroyed.
//   6. The software/Vail link is gated on the I/O thread via TcpClient::setKzFrameFilter and
//      VailCatRouting::Route using per-source epochs so an open key-down can never be orphaned:
//      KzEgress::SoftwareLink::send tags each KZD with the current softwareEpoch() and
//      eligibility, and stamps the closing KZU with its preceding KZD's epoch. The I/O filter
//      rejects stale or ineligible KZDs (including across device switches) while always admitting
//      the KZU matching an already-forwarded KZD; Vail's route enforces the same epoch contract
//      for KZD/KZU/RX;. KPOD+ frames (Source::Kpod) bypass the filter unconditionally.
//
// PTT from the key or pedal: not this class's job
// -----------------------------------------------
//   This class keys PTT from nothing. On both HaliKey transports the device's contact can key PTT in a
//   voice mode, off by default, and that lives on DevicePttController (not this class), which
//   applies hardware/pttgate.h. Asked for in #208 by the device's maker.
//
//   The rule is his: one contact means CW in CW and PTT in a voice mode, and the receiving software
//   decides which. On MIDI he sends note 31 alongside the lever's note 20, so the two are already
//   separate messages. On the serial device there is only CTS, shared by the pedal and the dit
//   lever — the sharing that withdrew footswitch PTT in `10700c1`. It does not bite under this
//   rule: in a voice mode the keyer is inhibited (see the inhibit above, and hardware/cwgate.h), so
//   a CTS closure has no CW meaning left to be confused with. The earlier objection only applied to
//   the wider feature, where the pedal had to mean PTT while the dit lever still meant CW.
//
//   The keyer still sees every MIDI note, mapped or not, because it counts its deltas from the
//   previous one. A footswitch plugged into the K4 itself is unaffected either way.
//
// Verification (before a release)
// -------------------------------
//   - HaliKey V1.4 and MIDI paddle keying at 20-50 WPM, Iambic A and B; Ultimatic; straight key
//   - KPOD+ keying unchanged (paddle → on-device keyer → EP02 → K4)
//   - Sidetone audible with a constant delay; silent while the KPOD+ owns CW
//   - Hold a paddle in CW and switch to SSB mid-press: keying stops, nothing stuck
//   - Esc mid-burst: keying stops, radio unkeyed
// =============================================================================

namespace VailSidetoneRouting {
class Route;
}

class CwController : public QObject {
    Q_OBJECT

public:
    CwController(RadioState *radioState, ConnectionController *connection, PaddleKeyer *keyer, ForwardingLink *link,
                 SidetoneGenerator *sidetone, HalikeyDevice *halikey, KpodPlusDevice *kpodPlus,
                 QObject *parent = nullptr);
    ~CwController() override;

    /// The KPOD+ has taken over CW keying, or given it back. Driven by HardwareController, which
    /// owns the device lifecycle policy (USB-003). While it's up, QK4's keyer keys nothing.
    void setKpodPlusGate(bool active);

    /// The operator set the K4's remote-keying key-down delay (KZL, 0-1000 ms). Sent, then read
    /// back, so RadioState holds what the radio took. The only place QK4 writes KZL.
    void setKeyDownInitialDelay(int ms);

    /// Esc: stop QK4's own keying now. The burst ends at its next element boundary; an open
    /// straight-key KZD gets its KZU. Vail aborts immediately and waits for held inputs to release.
    void stopKeying();

private:
    void wireKeyingRoutes();
    void configureVailKeyer();
    void updateVailKeying();
    void updateVailSidetone(bool forceReset = false);
    void applySpeed();
    void applyMode();
    void applyReversal();
    void updateInhibit();
    void onPaddle(bool dah, bool asserted, double deltaTime);

    RadioState *m_radioState;
    ConnectionController *m_connection;
    PaddleKeyer *m_keyer;          // owned by HardwareController
    ForwardingLink *m_link;        // owned by HardwareController
    SidetoneGenerator *m_sidetone; // owned by HardwareController
    HalikeyDevice *m_halikey;      // owned by HardwareController
    KpodPlusDevice *m_kpodPlus;    // owned by HardwareController

    QMetaObject::Connection m_paddleConnection;
    QMetaObject::Connection m_vailSidetoneConnection;

    std::shared_ptr<std::atomic<bool>> m_vailSelected = std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<std::atomic<bool>> m_kpodPlusOwnsCw = std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<std::atomic<bool>> m_vailComputerSidetone = std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<std::atomic<quint64>> m_vailSidetoneGeneration = std::make_shared<std::atomic<quint64>>(0);
    std::shared_ptr<std::atomic<bool>> m_vailSidetoneGate = std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<VailSidetoneRouting::Route> m_vailSidetoneRoute;
    bool m_vailSidetoneAllowed = false;

    // Main thread only.
    bool m_radioReady = false;
    bool m_kpodPlusGate = false;
    bool m_isPro = false;
    bool m_sidetoneStreamWanted = false; // last value sent to SidetoneGenerator::setStreamWanted

    // true only for V1.4 serial (deviceType 0): HaliKey MIDI and HaliKey Pro reach the keyer
    // through the raw MIDI sink, and Vail bypasses the software keyer altogether.
    std::atomic<bool> m_cachedIsV14{true};
    // The K4's KP paddle orientation is Reverse.
    std::atomic<bool> m_reversed{false};
};

#endif // CWCONTROLLER_H
