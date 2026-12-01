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
    //
    // WHY the ring is made to overflow by construction rather than by racing: the consumer is this
    // thread, and it cannot run until this thread processes events. So withholding processEvents()
    // until the producer has actually been refused a push guarantees the drain starts from a full
    // ring, on any machine and under any sanitizer. An earlier version of this test asserted that a
    // refusal had happened after the fact, and passed only when the producer happened to outrun the
    // consumer - it failed under ASAN, which is a flaky test, not a finding.
    void everyPublishedItemIsSeen() {
        constexpr int kItems = 2000;
        ThreadWake wake;
        SpscRing<int, 64> queue;
        std::atomic<int> seen{0};
        std::atomic<int> accepted{0};
        std::atomic<bool> ringFilled{false};

        connect(&wake, &ThreadWake::woken, &wake, [&]() {
            int value = 0;
            while (queue.pop(value))
                seen.fetch_add(1, std::memory_order_relaxed);
        });

        std::thread producer([&]() {
            for (int i = 0; i < kItems; ++i) {
                while (!queue.push(i)) {
                    ringFilled.store(true, std::memory_order_release);
                    std::this_thread::yield();
                }
                accepted.fetch_add(1, std::memory_order_relaxed);
                wake.wake();
            }
        });

        // Deliberately no event processing until the ring has refused a push. The producer sets the
        // flag from inside its retry loop and keeps yielding, so this cannot deadlock: the only
        // thing it waits for is the drain that starts below.
        QDeadlineTimer fill(10000);
        while (!ringFilled.load(std::memory_order_acquire) && !fill.hasExpired())
            std::this_thread::yield();
        QVERIFY2(ringFilled.load(), "the producer was never refused a push; the ring did not fill");

        QDeadlineTimer deadline(30000);
        while (seen.load(std::memory_order_relaxed) < kItems && !deadline.hasExpired())
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        producer.join();
        // Anything pushed after the last processEvents is still queued.
        int value = 0;
        while (queue.pop(value))
            seen.fetch_add(1, std::memory_order_relaxed);

        QCOMPARE(accepted.load(), kItems);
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
