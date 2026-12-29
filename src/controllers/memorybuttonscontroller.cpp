#include "memorybuttonscontroller.h"

#include "connectioncontroller.h"

#include <QEvent>
#include <QMouseEvent>
#include <QPushButton>

MemoryButtonsController::MemoryButtonsController(ConnectionController *connection, QPushButton *m1, QPushButton *m2,
                                                 QPushButton *m3, QPushButton *m4, QPushButton *rec, QPushButton *store,
                                                 QPushButton *rcl, QObject *parent)
    : QObject(parent), m_connection(connection), m_m1Btn(m1), m_m2Btn(m2), m_m3Btn(m3), m_m4Btn(m4), m_recBtn(rec),
      m_storeBtn(store), m_rclBtn(rcl) {

    // Primary (left-click) actions — map each button to its K4 SW command.
    connect(m1, &QPushButton::clicked, this, [this]() { handleMemoryKey("SW17;"); });
    connect(m2, &QPushButton::clicked, this, [this]() { handleMemoryKey("SW51;"); });
    connect(m3, &QPushButton::clicked, this, [this]() { handleMemoryKey("SW18;"); });
    connect(m4, &QPushButton::clicked, this, [this]() { handleMemoryKey("SW52;"); });
    connect(rec, &QPushButton::clicked, this, [this]() { m_connection->sendCAT("SW19;"); });

    // WHY not SW20 / SW34 on click: those press the radio's own STORE and RCL keys, which open the
    // channel list on the K4's front panel — where an operator sitting at a remote client cannot
    // see it, let alone choose from it. QK4 shows the list itself (MemoryController) and only
    // sends SW20/SW34 paired with M1-M4 if the operator chooses a per-band Quick Memory.
    connect(store, &QPushButton::clicked, this, &MemoryButtonsController::storeRequested);
    connect(rcl, &QPushButton::clicked, this, &MemoryButtonsController::recallRequested);

    for (auto *button : {m1, m2, m3, m4}) {
        button->installEventFilter(this);
    }
    rec->installEventFilter(this);
    store->installEventFilter(this);
    rcl->installEventFilter(this);
}

void MemoryButtonsController::setQuickMemoryMode(QuickMemoryMode mode) {
    m_quickMemoryMode = mode;
}

void MemoryButtonsController::handleMemoryKey(const char *switchCode) {
    if (m_quickMemoryMode == QuickMemoryMode::None) {
        m_connection->sendCAT(QLatin1String(switchCode));
        return;
    }

    // WHY SW20/SW34 followed directly by M1-M4: the K4 has no dedicated CAT command for per-band
    // Quick Memories (D12 lists MC as pending and MCDF covers only channels 001-200). Sending
    // SW20/SW34 and the M1-M4 switch sequentially matches the front-panel Store/Recall -> M1-M4
    // flow (measured on a K4D at RVM03.57).
    const char *prefix = (m_quickMemoryMode == QuickMemoryMode::Store) ? "SW20;" : "SW34;";
    m_quickMemoryMode = QuickMemoryMode::None;
    m_connection->sendCAT(QLatin1String(prefix));
    m_connection->sendCAT(QLatin1String(switchCode));
    emit quickMemoryCompleted();
}

bool MemoryButtonsController::eventFilter(QObject *watched, QEvent *event) {
    if (event->type() == QEvent::MouseButtonPress) {
        auto *mouseEvent = static_cast<QMouseEvent *>(event);
        if (mouseEvent->button() == Qt::RightButton) {
            if (watched == m_m1Btn || watched == m_m2Btn || watched == m_m3Btn || watched == m_m4Btn) {
                // WHY suppress right-click while Store/Recall is open: M1-M4 hold repeats a TX
                // message, which has no Quick Memory meaning and would key the radio unexpectedly.
                if (m_quickMemoryMode != QuickMemoryMode::None)
                    return true;
                if (watched == m_m1Btn)
                    m_connection->sendCAT("SW162;"); // M1 hold
                else if (watched == m_m2Btn)
                    m_connection->sendCAT("SW163;"); // M2 hold
                else if (watched == m_m3Btn)
                    m_connection->sendCAT("SW164;"); // M3 hold
                else
                    m_connection->sendCAT("SW165;"); // M4 hold
                return true;
            } else if (watched == m_recBtn) {
                m_connection->sendCAT("SW137;"); // BANK
                return true;
            } else if (watched == m_storeBtn) {
                m_connection->sendCAT("SW138;"); // AF REC
                return true;
            } else if (watched == m_rclBtn) {
                m_connection->sendCAT("SW139;"); // AF PLAY
                return true;
            }
        }
    }
    return QObject::eventFilter(watched, event);
}
