#pragma once

#include <functional>
#include <mutex>
#include <string>

namespace Bridge {

enum class LogLevel {
    Info,
    Warning,
    Error,
};

// Thread-safe logging sink. Console tools attach a stdout sink; the GUI
// attaches a sink that PostMessage()s a heap-allocated string to the main
// window so worker threads never touch HWNDs directly.
class Logger {
public:
    using Sink = std::function<void(LogLevel, const std::wstring&)>;

    static Logger& Instance();

    void SetSink(Sink sink);
    void Log(LogLevel level, const std::wstring& message);

    void Info(const std::wstring& message) { Log(LogLevel::Info, message); }
    void Warning(const std::wstring& message) { Log(LogLevel::Warning, message); }
    void Error(const std::wstring& message) { Log(LogLevel::Error, message); }

private:
    std::mutex m_mutex;
    Sink m_sink;
};

} // namespace Bridge
