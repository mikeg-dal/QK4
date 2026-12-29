#include <QFileInfo>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <memory>

#include "controllers/connectioncontroller.h"
#include "controllers/memorybuttonscontroller.h"
#include "network/protocol.h"

class TestMemoryButtons : public QObject {
    Q_OBJECT

private:
    QTemporaryDir m_settings;
    QTcpServer m_server;
    Protocol m_protocol;
    QStringList m_commands;
    std::unique_ptr<ConnectionController> m_connection;
    QString m_nativeSettingsPath;
    QVariantMap m_nativeSettingsValues;
    bool m_nativeSettingsExisted = false;

    QVariantMap nativeSettingsValues() const {
        const QSettings settings(QSettings::NativeFormat, QSettings::UserScope, QStringLiteral("QK4"),
                                 QStringLiteral("QK4"));
        QVariantMap values;
        for (const QString &key : settings.allKeys())
            values.insert(key, settings.value(key));
        return values;
    }

private slots:
    void initTestCase() {
        const QSettings native(QSettings::NativeFormat, QSettings::UserScope, QStringLiteral("QK4"),
                               QStringLiteral("QK4"));
        m_nativeSettingsPath = native.fileName();
        m_nativeSettingsExisted = QFileInfo::exists(m_nativeSettingsPath);
        m_nativeSettingsValues = nativeSettingsValues();

        QVERIFY(m_settings.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settings.path());
        QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, m_settings.path() + "/system");
        // WHY: ConnectionController reads RadioSettings' explicitly named QK4 store on connect.
        // Prove the redirect before constructing it; changing the application name would not work.
        const QSettings probe(QSettings::defaultFormat(), QSettings::UserScope, QStringLiteral("QK4"),
                              QStringLiteral("QK4"));
        QVERIFY2(probe.fileName().startsWith(m_settings.path() + "/"), "QK4 settings were not redirected");

        QVERIFY(m_server.listen(QHostAddress::LocalHost, 0));
        connect(&m_server, &QTcpServer::newConnection, this, [this]() {
            auto *socket = m_server.nextPendingConnection();
            connect(&m_protocol, &Protocol::catResponseReceived, socket, [socket](const QString &command) {
                if (command.startsWith("PING"))
                    socket->write(Protocol::buildCATPacket("PONG" + command.mid(4)));
            });
            connect(socket, &QTcpSocket::readyRead, this,
                    [this, socket, authRemaining = Protocol::buildAuthData(QString()).size()]() mutable {
                        QByteArray bytes = socket->readAll();
                        if (authRemaining > 0) {
                            const auto consumed = qMin(authRemaining, bytes.size());
                            authRemaining -= consumed;
                            bytes.remove(0, consumed);
                            if (authRemaining == 0)
                                socket->write(Protocol::buildCATPacket("ID4;"));
                        }
                        m_protocol.parse(bytes);
                    });
        });
        connect(&m_protocol, &Protocol::catResponseReceived, this, [this](const QString &command) {
            if (!command.startsWith("PING"))
                m_commands.append(command);
        });

        m_connection = std::make_unique<ConnectionController>();
        RadioEntry radio;
        radio.host = "127.0.0.1";
        radio.port = m_server.serverPort();
        radio.password.clear();
        radio.useTls = false;
        radio.streamingLatency = 3;
        m_connection->connectToRadio(radio);
        QTRY_VERIFY(m_connection->isConnected());
        QTRY_VERIFY(m_commands.contains("SL3;"));
    }

    void mouseActionsSendOnlyTheirMappedCommand_data() {
        QTest::addColumn<int>("buttonIndex");
        QTest::addColumn<int>("mouseButton");
        QTest::addColumn<QString>("expectedCAT");
        const QStringList names{"M1", "M2", "M3", "M4", "REC", "STORE", "RCL"};
        const QStringList left{"SW17;", "SW51;", "SW18;", "SW52;", "SW19;", "", ""};
        for (int i = 0; i < names.size(); ++i) {
            QTest::newRow(qPrintable(names[i] + "-left")) << i << int(Qt::LeftButton) << left[i];
            QTest::newRow(qPrintable(names[i] + "-middle")) << i << int(Qt::MiddleButton) << QString();
        }
        const QStringList alternate{"SW137;", "SW138;", "SW139;"};
        for (int i = 0; i < alternate.size(); ++i) {
            const int buttonIndex = i + 4;
            QTest::newRow(qPrintable(names[buttonIndex] + "-right"))
                << buttonIndex << int(Qt::RightButton) << alternate[i];
        }
        QTest::newRow("M1-right") << 0 << int(Qt::RightButton) << QString("SW162;");
        QTest::newRow("M2-right") << 1 << int(Qt::RightButton) << QString("SW163;");
        QTest::newRow("M3-right") << 2 << int(Qt::RightButton) << QString("SW164;");
        QTest::newRow("M4-right") << 3 << int(Qt::RightButton) << QString("SW165;");
    }

    void mouseActionsSendOnlyTheirMappedCommand() {
        QFETCH(int, buttonIndex);
        QFETCH(int, mouseButton);
        QFETCH(QString, expectedCAT);
        QPushButton m1("M1"), m2("M2"), m3("M3"), m4("M4"), rec("REC"), store("STORE"), rcl("RCL");
        QPushButton *buttons[]{&m1, &m2, &m3, &m4, &rec, &store, &rcl};
        MemoryButtonsController controller(m_connection.get(), &m1, &m2, &m3, &m4, &rec, &store, &rcl);
        QSignalSpy storeSpy(&controller, &MemoryButtonsController::storeRequested);
        QSignalSpy recallSpy(&controller, &MemoryButtonsController::recallRequested);
        QVERIFY(storeSpy.isValid());
        QVERIFY(recallSpy.isValid());
        m_commands.clear();

        QTest::mouseClick(buttons[buttonIndex], Qt::MouseButton(mouseButton));
        // WHY: the trailing query is a barrier through the real I/O queue and TCP socket, so an
        // absent command or a stray tap cannot pass just because its queued write has not run yet.
        m_connection->sendCAT("ID;");
        QTRY_VERIFY(m_commands.contains("ID;"));
        QStringList wanted;
        if (!expectedCAT.isEmpty())
            wanted.append(expectedCAT);
        wanted.append("ID;");
        QCOMPARE(m_commands, wanted);
        QCOMPARE(storeSpy.count(), int(buttonIndex == 5 && mouseButton == int(Qt::LeftButton)));
        QCOMPARE(recallSpy.count(), int(buttonIndex == 6 && mouseButton == int(Qt::LeftButton)));
    }

    void quickMemoryStoreAndRecallSendSwitchPairAndDisarm_data() {
        QTest::addColumn<int>("mode");
        QTest::addColumn<int>("buttonIndex");
        QTest::addColumn<QString>("prefixCAT");
        QTest::addColumn<QString>("keyCAT");

        const QStringList keys{"SW17;", "SW51;", "SW18;", "SW52;"};
        for (int i = 0; i < keys.size(); ++i) {
            const QString slot = QStringLiteral("M%1").arg(i + 1);
            QTest::newRow(qPrintable("store-" + slot))
                << int(MemoryButtonsController::QuickMemoryMode::Store) << i << QString("SW20;") << keys[i];
            QTest::newRow(qPrintable("recall-" + slot))
                << int(MemoryButtonsController::QuickMemoryMode::Recall) << i << QString("SW34;") << keys[i];
        }
    }

    void quickMemoryStoreAndRecallSendSwitchPairAndDisarm() {
        QFETCH(int, mode);
        QFETCH(int, buttonIndex);
        QFETCH(QString, prefixCAT);
        QFETCH(QString, keyCAT);

        QPushButton m1("M1"), m2("M2"), m3("M3"), m4("M4"), rec("REC"), store("STORE"), rcl("RCL");
        QPushButton *buttons[]{&m1, &m2, &m3, &m4};
        MemoryButtonsController controller(m_connection.get(), &m1, &m2, &m3, &m4, &rec, &store, &rcl);
        QSignalSpy completedSpy(&controller, &MemoryButtonsController::quickMemoryCompleted);
        QVERIFY(completedSpy.isValid());

        controller.setQuickMemoryMode(MemoryButtonsController::QuickMemoryMode(mode));
        m_commands.clear();
        QTest::mouseClick(buttons[buttonIndex], Qt::LeftButton);
        m_connection->sendCAT("ID;");
        QTRY_VERIFY(m_commands.contains("ID;"));
        QCOMPARE(m_commands, QStringList({prefixCAT, keyCAT, "ID;"}));
        QCOMPARE(completedSpy.count(), 1);
        QCOMPARE(controller.quickMemoryMode(), MemoryButtonsController::QuickMemoryMode::None);

        // Once disarmed, the next click on the same key plays the message memory again.
        m_commands.clear();
        QTest::mouseClick(buttons[buttonIndex], Qt::LeftButton);
        m_connection->sendCAT("ID;");
        QTRY_VERIFY(m_commands.contains("ID;"));
        QCOMPARE(m_commands, QStringList({keyCAT, "ID;"}));
        QCOMPARE(completedSpy.count(), 1);
    }

    void quickMemorySuppressesRepeatAndFollowsModeTransitions() {
        QPushButton m1("M1"), m2("M2"), m3("M3"), m4("M4"), rec("REC"), store("STORE"), rcl("RCL");
        MemoryButtonsController controller(m_connection.get(), &m1, &m2, &m3, &m4, &rec, &store, &rcl);
        QSignalSpy completedSpy(&controller, &MemoryButtonsController::quickMemoryCompleted);
        QVERIFY(completedSpy.isValid());

        controller.setQuickMemoryMode(MemoryButtonsController::QuickMemoryMode::Store);
        m_commands.clear();
        for (QPushButton *btn : {&m1, &m2, &m3, &m4})
            QTest::mouseClick(btn, Qt::RightButton);
        QTest::mouseClick(&m1, Qt::MiddleButton);
        m_connection->sendCAT("ID;");
        QTRY_VERIFY(m_commands.contains("ID;"));
        QCOMPARE(m_commands, QStringList({"ID;"}));
        QCOMPARE(completedSpy.count(), 0);
        QCOMPARE(controller.quickMemoryMode(), MemoryButtonsController::QuickMemoryMode::Store);

        // Switching from Store to Recall before tapping M2 sends RCL (SW34) rather than STORE.
        controller.setQuickMemoryMode(MemoryButtonsController::QuickMemoryMode::Recall);
        m_commands.clear();
        QTest::mouseClick(&m2, Qt::LeftButton);
        m_connection->sendCAT("ID;");
        QTRY_VERIFY(m_commands.contains("ID;"));
        QCOMPARE(m_commands, QStringList({"SW34;", "SW51;", "ID;"}));
        QCOMPARE(completedSpy.count(), 1);

        // Clearing back to None (overlay dismissed) restores normal message playback on M1.
        controller.setQuickMemoryMode(MemoryButtonsController::QuickMemoryMode::Store);
        controller.setQuickMemoryMode(MemoryButtonsController::QuickMemoryMode::None);
        m_commands.clear();
        QTest::mouseClick(&m1, Qt::LeftButton);
        m_connection->sendCAT("ID;");
        QTRY_VERIFY(m_commands.contains("ID;"));
        QCOMPARE(m_commands, QStringList({"SW17;", "ID;"}));
        QCOMPARE(completedSpy.count(), 1);
    }

    void cleanupTestCase() {
        m_connection.reset();
        QCOMPARE(QFileInfo::exists(m_nativeSettingsPath), m_nativeSettingsExisted);
        QVERIFY2(nativeSettingsValues() == m_nativeSettingsValues, "The operator's native QK4 settings changed");
    }
};

QTEST_MAIN(TestMemoryButtons)
#include "test_memorybuttons.moc"
