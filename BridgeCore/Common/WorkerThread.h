#pragma once

#include <atomic>
#include <thread>

namespace Bridge {

// Base class for the network/dongle worker threads. Derived classes implement
// RunLoop() and should periodically check StopRequested() to exit promptly.
class WorkerThread {
public:
    WorkerThread() = default;
    virtual ~WorkerThread() { Stop(); }

    WorkerThread(const WorkerThread&) = delete;
    WorkerThread& operator=(const WorkerThread&) = delete;

    void Start() {
        if (m_thread.joinable()) {
            return;
        }
        m_stop = false;
        m_thread = std::thread([this] { RunLoop(); });
    }

    void Stop() {
        m_stop = true;
        OnStopRequested();
        if (m_thread.joinable()) {
            m_thread.join();
        }
    }

    bool IsRunning() const { return m_thread.joinable(); }

protected:
    bool StopRequested() const { return m_stop.load(std::memory_order_relaxed); }

    // Override to unblock a WaitForMultipleObjects()/recv() wait promptly when
    // Stop() is called (e.g. SetEvent on a stop-event handle).
    virtual void OnStopRequested() {}

    virtual void RunLoop() = 0;

private:
    std::thread m_thread;
    std::atomic<bool> m_stop{false};
};

} // namespace Bridge
