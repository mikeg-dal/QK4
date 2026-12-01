// SPDX-License-Identifier: GPL-3.0-or-later
//
// Waking a thread's event loop from a real-time thread, without allocating.
//
// A real-time thread may not emit a queued Qt signal: a queued emit allocates a QMetaCallEvent and
// locks the receiver's post-event queue, and CONVENTIONS Rule 16 forbids both. The way out is to
// publish the data in a lock-free queue (utils/spscring.h) and poke the consumer's event loop
// through a pipe (Unix) or an auto-reset event (Windows) watched by a Qt notifier. One non-blocking
// system call, no allocation, no lock.
//
// This is the mechanism network/kzegress.h has used for KZ frames since the keyer was ported; it is
// pulled out here so a second real-time producer does not copy it. KzEgress still carries its own
// copy: it is the CW keying hot path and moving it is a change of its own, gated by KzEgressTests.
//
// Use it like this, with the publish BEFORE the wake:
//
//     // real-time thread
//     if (m_queue.push(edge))     // lock-free, no allocation
//         m_wake.wake();          // one system call
//
//     // owning thread, connected to woken()
//     Edge edge;
//     while (m_queue.pop(edge))
//         handle(edge);
//
// Wake-ups coalesce: several wake() calls may produce one woken(), so the consumer must drain until
// the queue is empty rather than assume one signal per item. What it may rely on is that a wake()
// is never lost - the fence in wake() orders the producer's publish before the pending flag, so
// either this wake() reaches the loop or a drain already under way is ordered after that publish.

#ifndef THREADWAKE_H
#define THREADWAKE_H

#include "utils/rtsan.h"

#include <QObject>
#include <QtGlobal>
#include <atomic>

#ifdef Q_OS_WIN
class QWinEventNotifier;
#else
class QSocketNotifier;
#endif

class ThreadWake : public QObject {
    Q_OBJECT

public:
    explicit ThreadWake(QObject *parent = nullptr);
    ~ThreadWake() override;

    ThreadWake(const ThreadWake &) = delete;
    ThreadWake &operator=(const ThreadWake &) = delete;

    /// Any thread, including a real-time one. Asks the owning thread's event loop to emit woken().
    void wake() noexcept QK4_NONBLOCKING;

    /// False when the OS refused a pipe or event at construction and wake() therefore falls back to
    /// a queued call, which allocates. Only for tests and diagnostics; a working OS never sees it.
    bool isNative() const;

signals:
    /// On this object's thread, after one or more wake() calls. Drain until empty: wakes coalesce.
    void woken();

private:
    void onWake();

    // WHY seq_cst and not acq_rel: it pairs with the fence in onWake() so a wake() racing a drain
    // cannot be swallowed by it. See the header comment.
    std::atomic<bool> m_pending{false};

#ifdef Q_OS_WIN
    void *m_event = nullptr; // HANDLE, auto-reset
    QWinEventNotifier *m_notifier = nullptr;
#else
    int m_wakeRead = -1;
    int m_wakeWrite = -1;
    QSocketNotifier *m_notifier = nullptr;
#endif
};

#endif // THREADWAKE_H
