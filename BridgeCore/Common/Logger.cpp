#include "Logger.h"

#include <cstdio>

namespace Bridge {

Logger& Logger::Instance() {
    static Logger instance;
    return instance;
}

void Logger::SetSink(Sink sink) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_sink = std::move(sink);
}

void Logger::Log(LogLevel level, const std::wstring& message) {
    Sink sinkCopy;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        sinkCopy = m_sink;
    }
    if (sinkCopy) {
        sinkCopy(level, message);
    } else {
        std::fwprintf(stderr, L"%ls\n", message.c_str());
    }
}

} // namespace Bridge
