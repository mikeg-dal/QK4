# QK4 Controller Map

> **Purpose:** if something is broken in the UI, find the owning controller here first.
> Each entry maps a user-visible feature → the controller that owns it → the file path.

Count the controllers with `ls src/controllers/*.h | wc -l`.

---

## Quick reference table

| If the user says… | Look at | Source |
|---|---|---|
| "My KPA1500 amp isn't showing status" | KPA1500UiController | `src/controllers/kpa1500uicontroller.cpp` |
| "The KPA1500 mini panel buttons don't work" | KPA1500UiController | same |
| "KPA1500 ANT button doesn't reach sub-antennas / LCD shows the wrong antenna" | KPA1500UiController → KPA1500Client::selectNextAntenna / antennaConnector | `src/network/kpa1500client.cpp`, `src/network/kpa1500antennas.cpp` |
| "Mode popup won't open / wrong VFO" | ModePopupController | `src/controllers/modepopupcontroller.cpp` |
| "Mode label shows wrong text (AFSK, DATA-A, +)" | ModeLabelController | `src/controllers/modelabelcontroller.cpp` |
| "VFO frequency display off by RIT offset" | VfoFrequencyController | `src/controllers/vfofrequencycontroller.cpp` |
| "Band selector doesn't switch bands / SAME band tap" | BandNavigationController | `src/controllers/bandnavigationcontroller.cpp` |
| "RIT/XIT label or wheel not working" | RitXitController | `src/controllers/ritxitcontroller.cpp` |
| "Main RX / Sub RX / TX popup buttons do wrong thing" | ButtonRowDispatcher | `src/controllers/buttonrowdispatcher.cpp` |
| "TX row buttons 5/6 wrong for CW vs SSB" | ButtonRowDispatcher | same |
| "AFX/AGC/APF button label wrong on Main/Sub RX row" | PopupManager::wireRxRowButtonLabels | `src/controllers/popupmanager.cpp` |
| "SUB / DIV indicator color wrong" | SubDivIndicatorController | `src/controllers/subdivindicatorcontroller.cpp` |
| "VFO B dim color wrong (SUB RX off state)" | SubDivIndicatorController | same |
| "SPLIT / VOX / QSK / TEST / ATU / MSG bank label wrong" | VfoRowIndicatorController | `src/controllers/vforowindicatorcontroller.cpp` |
| "TX triangle color not red on transmit" | TxStateController | `src/controllers/txstatecontroller.cpp` |
| "TX meters (Po / ALC / COMP / SWR / Id) not updating" | TxStateController | same |
| "VFO AGC / preamp / attenuator / NB / NR indicator wrong" | ProcessingDisplayController | `src/controllers/processingdisplaycontroller.cpp` |
| "Antenna label text (TX / RX Main / RX Sub) wrong" | AntennaDisplayController | `src/controllers/antennadisplaycontroller.cpp` |
| "Antenna config popup (ANT CFG button) not working" | AntennaConfigController | `src/controllers/antennaconfigcontroller.cpp` |
| "Filter indicator shape / position wrong" | FilterIndicatorWidget (Direct Observation — no controller) | `src/ui/widgets/filterindicatorwidget.cpp` |
| "Clicking FIL1/2/3 under a VFO doesn't change the filter preset" | RightSideController::cycleFilterPreset | `src/controllers/rightsidecontroller.cpp` |
| "Side panel knob values (BW/SHFT, power, mic gain) wrong" | SideControlDisplayController | `src/controllers/sidecontroldisplaycontroller.cpp` |
| "Side panel shows CW knobs (WPM/PITCH) instead of voice (MIC/CMP) or vice versa" | SideControlDisplayController | same |
| "Side panel scroll wheels (WPM/Power/BW/HI/LO/RFGain/etc.) wrong" | SideControlScrollController | `src/controllers/sidecontrolscrollcontroller.cpp` |
| "Right side panel button (PRE/NB/NR/NTCH/FIL/AB/REV/SPOT/MODE/PF1-4/RATE/LOCK/SUB) wrong" | RightSideController | `src/controllers/rightsidecontroller.cpp` |
| "Clicking a frequency digit doesn't change the tuning rate (underline)" | VfoFrequencyController::setTuningRateFromDigit | `src/controllers/vfofrequencycontroller.cpp` |
| "FREQ ENT doesn't open frequency entry / opens it on the wrong VFO" | RightSideController (frequencyEntryRequested) → VfoFrequencyController::toggleFrequencyEntry | `src/controllers/vfofrequencycontroller.cpp` |
| "Memory buttons M1-M4 / REC / STORE / RCL left/right click wrong" | MemoryButtonsController | `src/controllers/memorybuttonscontroller.cpp` |
| "Memory keys the wrong size or overlapping" | MemoryKeyRow (built by MainWindow, no controller) | `src/ui/widgets/memorykeyrow.cpp` |
| "B-SET label visibility wrong (still showing SPLIT when B-SET on)" | VfoRowIndicatorController | `src/controllers/vforowindicatorcontroller.cpp` |
| "Side panel BW/SHFT color wrong on Sub-RX active (B-SET)" | SideControlDisplayController | `src/controllers/sidecontroldisplaycontroller.cpp` |
| "Menu overlay / MEDF system not working" | MenuController | `src/controllers/menucontroller.cpp` |
| "STO / RCL do nothing, or the memory list is empty, or a recalled channel does not arrive" | MemoryController | `src/controllers/memorycontroller.cpp` |
| "Feature menu bar (ATTN/NB/NR/NOTCH) not working" | FeatureMenuController | `src/controllers/featuremenucontroller.cpp` |
| "Text decode window not opening / updating" | TextDecodeController | `src/controllers/textdecodecontroller.cpp` |
| "Band/Display/Fn/Main RX/Sub RX/TX popup won't open or close" | PopupManager | `src/controllers/popupmanager.cpp` |
| "Fn popup macro buttons not sending CAT" | MacroController | `src/controllers/macrocontroller.cpp` |
| "PF1-PF4 / F1-F12 keyboard shortcuts / KPOD macro buttons" | MacroController | same |
| "Macro editor won't open / edits not kept" | PopupManager (owns `MacroDialog`) | `src/controllers/popupmanager.cpp`, `src/ui/dialogs/macrodialog.cpp` |
| "Connection to K4 / status indicator wrong" | ConnectionController + MainWindow::updateConnectionState | `src/controllers/connectioncontroller.cpp` + `src/mainwindow.cpp` |
| "Top status bar label / KPA1500 badge wrong" | StatusBarController | `src/controllers/statusbarcontroller.cpp` |
| "Power button does nothing / no power-off confirm" | StatusBarController (owns the `ConfirmPopup`, sends `PS0;`) | `src/controllers/statusbarcontroller.cpp` |
| "Audio (RX/TX, PTT) not working" | AudioController | `src/controllers/audiocontroller.cpp` |
| "PTT does nothing in voice modes" / microphone banner on screen | AudioController → TxAudioPipeline | `src/audio/txaudiopipeline.cpp` `setupAudioInput()` (rate rule: `src/audio/audioresampler.h`, wording: `src/audio/micrate.h`) |
| "Radio stays keyed after I stop transmitting" | TransmitController | `src/controllers/transmitcontroller.cpp` (decision: `src/models/transmitowner.h`) |
| "My HaliKey's key, paddle or pedal doesn't transmit in SSB" | DevicePttController, applying `src/hardware/pttgate.h` | `src/controllers/devicepttcontroller.cpp` |
| "The PTT switch did nothing until I let go and pressed again" | same — that is the rule, not a bug: only a press made while keying is allowed engages | same |
| "The PTT switch works in SSB but not CW" | same — in CW the keyer has the device; a PTT contact there would also be a straight key | same |
| "Radio keyed itself when I changed mode / plugged the HaliKey in" | same — a switch already held must never key; if it does, the gate's edge handling broke | same |
| "PTT indicator lit but nothing is transmitting (or the reverse)" | TransmitController | same |
| "WSJT-X keyed while I was already transmitting" | TransmitController | same |
| "KPOD knob / KPOD+ / HaliKey device not detected" | HardwareController | `src/controllers/hardwarecontroller.cpp` |
| "Enable K-Pod does nothing / device opens with the box unchecked" | HardwareController, applying `src/hardware/usbdevicelifecycle.h` | same |
| "Unplugging a K-Pod raised two popups, or unchecking the box raised one" | same — effects come from state EDGES | same |
| "CW keying / paddle / sidetone wrong" | CwController | `src/controllers/cwcontroller.cpp` |
| "CW over the network breaks up" / "Key-Down Delay won't change" | CwController (`setKeyDownInitialDelay`, KZL) + CW Keyer page | `src/controllers/cwcontroller.cpp`, `src/ui/pages/cwkeyerpage.cpp` |
| "My foot pedal on the HaliKey does nothing" | Withdrawn on purpose — see the note in `src/controllers/cwcontroller.h` | n/a |
| "Spectrum / panadapter / click-tune not working" | SpectrumController | `src/controllers/spectrumcontroller.cpp` |
| "VFO mini-pan doesn't follow the radio's MINI-PAN button" / "mini-pan stuck open after reconnect" | SpectrumController | `src/controllers/spectrumcontroller.cpp` |
| "DX cluster spots not appearing / cluster connect fail" | DxClusterController | `src/controllers/dxclustercontroller.cpp` |
| "Removed a cluster and another shows the wrong status / opens twice" | DxClusterController (`removeCluster`), DxClusterPage | `src/controllers/dxclustercontroller.cpp`, `src/ui/pages/dxclusterpage.cpp` |
| "WSJT-X / QLog / RumLogNG over TCI: no connect, no audio, PTT or CW wrong" | TciController | `src/controllers/tcicontroller.cpp` (server: `src/network/tciserver.cpp`) |
| "TCI Server options tab status or client list wrong" | TciServerPage | `src/ui/pages/tciserverpage.cpp` |
| "An Options page is clipped, too wide, or laid out differently from the others" | OptionsPageLayout (no controller) | `src/ui/pages/optionspagelayout.cpp` |

---

## What's still in MainWindow (and why)

`wc -l src/mainwindow.cpp` gives its current size. What remains is genuinely MainWindow responsibility:

- **Widget construction** — `setupUi()` and `setupVfoSection()` build the window layout tree, including the memory key row (`MemoryKeyRow::create`). This is MainWindow's job; controllers observe widgets they don't own.
- **Setup helpers** — `setupControllers()`, `setupNotificationWidget()`, `setupConnectionWiring()`, `setupRadioStateWiring()`, `setupSpectrumDataRouting()`, `setupHardwareController()`, `setupCatServer()`, `setupMenuBar()`. Construction orchestration.
- **Event filter dispatch** — `eventFilter()` routes widget-level mouse events to the right controller. MainWindow is the natural dispatcher because it owns the top-level event filter installation.
- **Connection lifecycle** — `onRadioReady()`, `onCatResponse()`, `onConnectionStateChanged()`, `onConnectionError()` orchestrate startup / teardown across multiple controllers. This is coordination, not feature logic.
- **resetUiForDisconnect()** — single place that calls each controller's / widget's reset on K4 disconnect. Also coordination.
- **Window chrome** — `closeEvent`, `moveEvent`, `keyPressEvent`. Native QMainWindow overrides.
- **closeAllPopups / closeNonPopupManagerPopups / toggleXPopup** — cross-controller popup coordination.

---

## The controllers at a glance

Grouped by concern:

### Core
- **ConnectionController** — TCP connection state machine, network I/O thread, CAT send
- **AudioController** — RX audio engine (audio thread), TX pipeline (AudioTX thread), the PTT gate
- **TransmitController** — the single owner of "are we transmitting". Every producer (PTT button, a device's PTT contact, XMIT, Esc, CAT client, TCI client, and the radio itself) asks it instead of writing the audio gate and the indicator directly. Records HOW each transmission was keyed so the release is the exact inverse. Esc is not a release: `operatorStop()` also always sends the K4's CW abort (`KY<04>;RX;`), because a KY macro or TCI `cw_macros` is keyed from the radio's buffer and never reaches the arbiter (#173). Decision logic is header-only in `src/models/transmitowner.h` and unit-tested standalone.
- **DevicePttController** — a PTT contact on a CW interface as push-to-talk: the device's own contact keys the transmitter while held, in USB/LSB/AM/FM, streaming QK4's Audio Input as the on-screen PTT button does (#208, asked for by the device's maker). Off by default. Both transports, by his rule that one contact means CW in CW and PTT in a voice mode with the software deciding: MIDI sends note 31 beside the lever's note 20, while the serial device has only CTS, shared by the pedal and the dit lever. That sharing withdrew footswitch PTT in `10700c1` but does not bite here, because in a voice mode the keyer is inhibited and a CTS closure has no CW meaning left to confuse it with. Keying is an EDGE — a switch already closed when voice mode is entered or the option turned on does nothing until released and pressed again — and a release is refused on no path. Decision logic is header-only in `src/hardware/pttgate.h` and unit-tested standalone; the contact itself is read on a real-time thread — RtMidi's callback, or the 1 ms serial poll — and reaches the main thread through a lock-free queue and `utils/threadwake.h`, never a queued signal (CONVENTIONS Rule 16).
- **SpectrumController** — panadapters, spectrum data routing, click-tune, passband overlays
- **HardwareController** — constructs + owns KPOD, KPOD+, HaliKey, PaddleKeyer (with its clock, link, sidetone scheduler and timer), SidetoneGenerator + their threads; KPOD tuning-knob → CAT; device-config push; signal forwarding. **Sole owner of USB device lifecycle policy**: holds one `UsbDeviceLifecycle::State` per device and applies the returned effects. The workers report arrival and loss; they do not decide to open. It also emits `kpodPlusOwnsCw(bool)` from that state, which is what the CW gate follows — detection is not ownership.
- **CwController** — CW keying orchestration across the HardwareController-owned devices: PaddleKeyer → K4 link, V1.4 lines and raw MIDI → keyer, keyer configuration from RadioState (speed, KP weight/mode/orientation, ML, KZL) and the HaliKey settings, and the keyer inhibit (radio not ready, not CW/CW_R, or the KPOD+ owning CW). Esc calls `stopKeying()`. See `cwcontroller.h` for the threading-invariant doc.
- **DxClusterController** — DX cluster client (multi-instance; spot cache)
- **TciController** — TCI 2.0 server for external apps: owns the TCI thread, `TciServer` and `TciAudioBridge`; maps client SETs to `CatFrames`, pushes `RadioState` snapshots to the server, routes TCI PTT/TX audio to `AudioController`. See `docs/tci-server-design.md`.

### Popup-family
- **PopupManager** — owns 16 popups and the `MacroDialog`: band, display, Fn, macro dialog, 3 button rows (Main/Sub/Tx), RX EQ, TX EQ, line in/out, mic input/config, VOX, SSB BW, keying weight, software list. Also wires RX-row button label state observers.
- **ModePopupController** — mode selector popup
- **MemoryController** — the K4's 200 frequency memories: owns `MemoryModel` and the RCL / STO list
  overlay over the panadapter, asks for `MCDF` and `MC` once the radio is ready (neither is in the
  RDY dump), and sends `MCR` / `MC`+`MCS`. STO and RCL open QK4's own list rather than pressing the
  radio's keys, which would open it on the front panel where a remote operator cannot see it, and
  coordinates with `MemoryButtonsController` (`attachButtons`) so M1–M4 still act as per-band Quick
  Memories while the list is open.
- **FeatureMenuController** — ATTN/NB/NR/NOTCH feature menu bar (`FeatureMenuBar`, a `K4PopupBase` popup)
- **AntennaConfigController** — three antenna-config popups (Main RX, Sub RX, TX)
- **MenuController** — K4 MEDF menu system + overlay

### Signal dispatch (plumbing)
- **ButtonRowDispatcher** — Main RX / Sub RX / TX button-row click → CAT / popup / mode-aware
- **MacroController** — Fn popup / PF1-4 / F1-F12 / KPOD macro dispatch
- **BandNavigationController** — band-popup selection → BN CAT + band-stack logic
- **SideControlScrollController** — SideControlPanel scroll-wheel handlers (WPM/pitch/mic/comp/power QRP-QRO/delay/BW/HI/LO/SHIFT/RF gain/squelch); shared HI/LO filter-edge math
- **RightSideController** — RightSidePanel button click → CAT / FeatureMenu / ModePopup / Macro dispatch. B-SET-aware APF + RATE + KHZ routing.
- **MemoryButtonsController** — M1-M4 / REC / STORE / RCL button dispatch. Left-click on M1-M4 / REC sends SW17/51/18/52/19; STORE / RCL request QK4's channel list through MemoryController. While the Store or Recall overlay is open, left-click on M1-M4 sends the K4 Quick Memory pair (SW20/SW34 + SW17/51/18/52) and closes the overlay, and right-click on M1-M4 is suppressed. Otherwise, right-click on M1-M4 sends hold SW162/163/164/165 (repeat), and on REC/STORE/RCL sends alt SW137/138/139 (BANK / AF REC / AF PLAY) via installed event filter.

### Display / indicator (RadioState → widget)
- **StatusBarController** — top status bar (clock, readings, K4+KPA status) and the power button's remote power-off `ConfirmPopup`
- **ModeLabelController** — VFO A/B mode label text (ESSB "+" suffix included)
- **VfoFrequencyController** — VFO A/B frequency display (RIT/XIT offset applied)
- **AntennaDisplayController** — TX / RX Main / RX Sub antenna label text
- **ProcessingDisplayController** — AGC/preamp/attenuator/NB/NR indicators on VFOs
- **SideControlDisplayController** — side panel knob values (BW/SHFT/HI/LO, power, mic gain, etc.), CW↔voice display swap
- **VfoRowIndicatorController** — SPLIT/B-SET/VOX/QSK/TEST/ATU/MSG-bank labels (SPLIT and B-SET share the same screen slot — mutually exclusive visibility)
- **SubDivIndicatorController** — SUB/DIV badges + VFO B dim state
- **TxStateController** — TX triangles + indicator colors + VFO meter mode flip + PA current calc
- **RitXitController** — RIT/XIT label state + wheel accumulator + click handlers + BSet-aware display routing
- **KPA1500UiController** — KPA1500 mini panel + amp status + client lifecycle
- **TextDecodeController** — lifecycle + CAT dispatch for the windows showing the K4's own on-radio decoder (CW / AFSK / FSK / PSK / DATA / SSB)

---

## When you extend

Adding a new user-visible feature?
1. If it's a popup → likely belongs in **PopupManager** (or a new popup controller)
2. If it's a status indicator → one of the `*DisplayController` or `*IndicatorController` classes
3. If it's a CAT-dispatching action → dispatcher / config controller
4. If it's a widget that needs RadioState reactions → new small presentation controller

Keep a new controller to one responsibility; if it grows past a few hundred lines, look for a split.
Some existing controllers are far larger (`wc -l src/controllers/*.cpp | sort -n | tail`); PopupManager,
TciController and SpectrumController are the known cases.
See `PATTERNS.md` → Controller Pattern for the dependency-injection / lifecycle rules.
