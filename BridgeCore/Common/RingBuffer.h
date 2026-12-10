#pragma once

#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>

namespace Bridge {

// Fixed-depth, thread-safe frame queue. When full, the oldest entry is dropped
// so a stalled consumer degrades to bounded latency instead of unbounded growth.
template <typename T>
class RingBuffer {
public:
    explicit RingBuffer(size_t capacity) : m_capacity(capacity) {}

    void Push(T value) {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_queue.size() >= m_capacity) {
                m_queue.pop_front();
            }
            m_queue.push_back(std::move(value));
        }
        m_cv.notify_one();
    }

    // Blocks until an item is available or the timeout elapses.
    std::optional<T> Pop(std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lock(m_mutex);
        if (!m_cv.wait_for(lock, timeout, [this] { return !m_queue.empty(); })) {
            return std::nullopt;
        }
        T value = std::move(m_queue.front());
        m_queue.pop_front();
        return value;
    }

    void Clear() {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_queue.clear();
    }

    size_t Size() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_queue.size();
    }

private:
    size_t m_capacity;
    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    std::deque<T> m_queue;
};

} // namespace Bridge
