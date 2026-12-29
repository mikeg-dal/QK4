#ifndef MEMORYBUTTONSCONTROLLER_H
#define MEMORYBUTTONSCONTROLLER_H

#include <QObject>

class ConnectionController;
class QPushButton;

// Owns the wiring for the K4 message memory buttons that sit just under
// the VFO row: M1-M4 (CW/voice/data message recall, or per-band Quick
// Memories while the STORE/RCL overlay is open), REC (record), STORE
// (store / save), RCL (recall). Left-click sends the K4's primary SW
// command for M1-M4 / REC; STORE / RCL request QK4's channel list.
// While STORE or RCL is open, left-click on M1-M4 sends the K4 Quick
// Memory pair (SW20/SW34 + M1-M4) and closes the overlay.
// Right-click is installed via an event filter on the controller:
// M1-M4 send the K4's hold commands to repeat (suppressed while
// STORE/RCL is open); REC/STORE/RCL send BANK / AF REC / AF PLAY.
class MemoryButtonsController : public QObject {
    Q_OBJECT

public:
    enum class QuickMemoryMode { None, Store, Recall };

    MemoryButtonsController(ConnectionController *connection, QPushButton *m1, QPushButton *m2, QPushButton *m3,
                            QPushButton *m4, QPushButton *rec, QPushButton *store, QPushButton *rcl,
                            QObject *parent = nullptr);

    QuickMemoryMode quickMemoryMode() const { return m_quickMemoryMode; }

public slots:
    void setQuickMemoryMode(QuickMemoryMode mode);

signals:
    // STORE and RCL open QK4's own channel list rather than pressing the radio's keys; MainWindow
    // connects these to MemoryController.
    void storeRequested();
    void recallRequested();
    void quickMemoryCompleted();

protected:
    // Right-click sends the hold/alternate SW command; other events fall through.
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void handleMemoryKey(const char *switchCode);

    ConnectionController *m_connection; // injected, not owned
    QPushButton *m_m1Btn;               // not owned (parent-managed)
    QPushButton *m_m2Btn;               // not owned
    QPushButton *m_m3Btn;               // not owned
    QPushButton *m_m4Btn;               // not owned
    QPushButton *m_recBtn;              // not owned
    QPushButton *m_storeBtn;            // not owned
    QPushButton *m_rclBtn;              // not owned
    QuickMemoryMode m_quickMemoryMode = QuickMemoryMode::None;
};

#endif // MEMORYBUTTONSCONTROLLER_H
