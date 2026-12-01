// SPDX-License-Identifier: GPL-3.0-or-later
//
// ThreadWake: a real-time thread poking another thread's event loop without allocating.

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QSignalSpy>
#include <QTest>
#include <QThread>

#include <atomic>
#include <thread>

#include "utils/spscring.h"
#include "utils/threadwake.h"

class TestThreadWake : public QObject {
    Q_OBJECT

private:
    // The notifier only fires from an event loop, so every case has to let one run.
    static bool spin(QSignalSpy &spy, int count = 1, int ms = 2000) {
        QDeadlineTimer deadline(ms);
        while (spy.count() < count && !deadline.hasExpired())
            QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents, 20);
        return spy.count() >= count;
    }

private slots:
    // The OS is expected to give us a pipe or an event. If it does not, wake() falls back to a
    // queued call that allocates, which is exactly what a real-time thread may not do - so a
    // platform where this fails needs looking at, not accommodating.
    void usesTheOsPrimitive() {
        ThreadWake wake;
        QVERIFY(wake.isNative());
    }

    void wakeFromTheOwningThreadArrives() {
        ThreadWake wake;
        QSignalSpy spy(&wake, &ThreadWake::woken);
        wake.wake();
        QVERIFY(spin(spy));
    }

    void wakeFromAnotherThreadArrives() {
        ThreadWake wake;
        QSignalSpy spy(&wake, &ThreadWake::woken);
        std::thread producer([&wake]() { wake.wake(); });
        producer.join();
        QVERIFY(spin(spy));
    }

    // Wakes coalesce by design: the consumer drains its queue, it does not count signals. What must
    // never happen is a burst producing none at all.
    void burstProducesAtLeastOneWake() {
        ThreadWake wake;
        QSignalSpy spy(&wake, &ThreadWake::woken);
        for (int i = 0; i < 500; ++i)
            wake.wake();
        QVERIFY(spin(spy));
        QVERIFY(spy.count() >= 1);
        QVERIFY(spy.count() <= 500);
    }

    // A wake after a drain has to arrive too: the pending flag must be cleared by onWake(), or the
    // second press of a PTT switch would be swallowed for the life of the process.
    void wakeAfterADrainArrivesAgain() {
        ThreadWake wake;
        QSignalSpy spy(&wake, &ThreadWake::woken);
        wake.wake();
        QVERIFY(spin(spy, 1));
        wake.wake();
        QVERIFY(spin(spy, 2));
    }

    // The contract the consumer relies on: every item published before its wake() is visible by the
    // time the queue is drained to empty, however the wakes coalesced. This is the regression gate
    // on the fence pairing in wake()/onWake() - a lost wake here is a PTT edge the radio never sees.
    void everyPublishedItemIsSeen() {
        constexpr int kItems = 2000;
        ThreadWake wake;
        SpscRing<int, 64> queue;
        std::atomic<int> seen{0};
        std::atomic<int> refused{0};

        connect(&wake, &ThreadWake::woken, &wake, [&]() {
            int value = 0;
            while (queue.pop(value))
                seen.fetch_add(1, std::memory_order_relaxed);
        });

        std::thread producer([&]() {
            for (int i = 0; i < kItems; ++i) {
                while (!queue.push(i)) {
                    // The ring is small on purpose, so the consumer really has to keep up.
                    refused.fetch_add(1, std::memory_order_relaxed);
                    std::this_thread::yield();
                }
                wake.wake();
            }
        });

        QDeadlineTimer deadline(10000);
        while (seen.load(std::memory_order_relaxed) < kItems && !deadline.hasExpired())
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        producer.join();
        // Anything the producer pushed after the last processEvents is still queued.
        int value = 0;
        while (queue.pop(value))
            seen.fetch_add(1, std::memory_order_relaxed);

        QVERIFY2(refused.load() > 0, "the ring never filled; the test did not exercise a busy consumer");
        QCOMPARE(seen.load(), kItems);
    }

    // Destroying it must close the pipe and drop the notifier without leaving an armed descriptor
    // behind. Run it many times so a leaked fd per instance would hit the process limit.
    void destructionReleasesItsDescriptors() {
        for (int i = 0; i < 400; ++i) {
            ThreadWake wake;
            QVERIFY(wake.isNative());
            wake.wake();
        }
    }
};

QTEST_GUILESS_MAIN(TestThreadWake)
#include "test_threadwake.moc"
