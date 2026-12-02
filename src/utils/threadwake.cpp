// SPDX-License-Identifier: GPL-3.0-or-later

#include "utils/threadwake.h"

#ifdef Q_OS_WIN
#include <QWinEventNotifier>
#include <windows.h>
#else
#include <QSocketNotifier>
#include <fcntl.h>
#include <unistd.h>
#endif

ThreadWake::ThreadWake(QObject *parent) : QObject(parent) {
#ifdef Q_OS_WIN
    m_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (m_event) {
        m_notifier = new QWinEventNotifier(static_cast<HANDLE>(m_event), this);
        connect(m_notifier, &QWinEventNotifier::activated, this, &ThreadWake::onWake);
    }
#else
    int fds[2];
    if (::pipe(fds) == 0) {
        m_wakeRead = fds[0];
        m_wakeWrite = fds[1];
        for (int fd : fds) {
            ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
            ::fcntl(fd, F_SETFD, FD_CLOEXEC);
        }
        // WHY a child created here, before the owner moves to its thread: QSocketNotifier follows a
        // moveToThread() of its parent and re-arms itself on the new thread's event loop.
        m_notifier = new QSocketNotifier(m_wakeRead, QSocketNotifier::Read, this);
        connect(m_notifier, &QSocketNotifier::activated, this, &ThreadWake::onWake);
    }
#endif
}

ThreadWake::~ThreadWake() {
#ifdef Q_OS_WIN
    delete m_notifier;
    if (m_event)
        CloseHandle(static_cast<HANDLE>(m_event));
#else
    delete m_notifier;
    if (m_wakeRead >= 0)
        ::close(m_wakeRead);
    if (m_wakeWrite >= 0)
        ::close(m_wakeWrite);
#endif
}

bool ThreadWake::isNative() const {
    return m_notifier != nullptr;
}

void ThreadWake::wake() noexcept {
    // WHY the fence before the exchange: the drain clears m_pending before it reads the producer's
    // queue (see onWake). Either this call sees the flag clear and pokes the loop, or the drain that
    // is about to run is ordered after the caller's publish and picks the item up.
    std::atomic_thread_fence(std::memory_order_seq_cst);
    if (m_pending.exchange(true, std::memory_order_acq_rel))
        return; // a wake-up is already on its way; they coalesce

    if (!m_notifier) {
        // Only if the OS refused a pipe or event at construction: a queued call still reaches the
        // loop, at the cost of an allocation on the calling thread.
        // WHY allowed: a degraded fallback that a working OS never reaches, and dropping the wake
        // instead would strand whatever the caller just published.
        RtSan::Allow allow;
        QMetaObject::invokeMethod(this, &ThreadWake::onWake, Qt::QueuedConnection);
        return;
    }
    // WHY allowed: the wake-up is one system call that cannot wait. The pipe is non-blocking (a full
    // one returns at once) and the event is auto-reset. RTSan reports any write() as I/O.
    RtSan::Allow allow;
#ifdef Q_OS_WIN
    SetEvent(static_cast<HANDLE>(m_event));
#else
    const char byte = 1;
    // A full pipe already holds a wake-up; nothing else can go wrong that a retry would fix.
    [[maybe_unused]] const auto written = ::write(m_wakeWrite, &byte, 1);
#endif
}

void ThreadWake::onWake() {
#ifndef Q_OS_WIN
    char sink[64];
    while (m_wakeRead >= 0 && ::read(m_wakeRead, sink, sizeof sink) > 0) {
    }
#endif
    m_pending.store(false, std::memory_order_seq_cst);
    std::atomic_thread_fence(std::memory_order_seq_cst);
    emit woken();
}
