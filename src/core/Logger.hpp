#pragma once

#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace mcmind {

enum class LogLevel {
    DEBUG,
    INFO,
    WARN,
    ERROR
};

struct LogEntry {
    int64_t timestamp_ms = 0;
    LogLevel level = LogLevel::INFO;
    std::string component;
    std::string message;
};

class Logger {
public:
    static Logger& instance();

    void setConsoleOutput(bool enabled);
    void setMinLevel(LogLevel level);
    void log(LogLevel level, const std::string& component, const std::string& message);

    void debug(const std::string& component, const std::string& msg) { log(LogLevel::DEBUG, component, msg); }
    void info(const std::string& component, const std::string& msg) { log(LogLevel::INFO, component, msg); }
    void warn(const std::string& component, const std::string& msg) { log(LogLevel::WARN, component, msg); }
    void error(const std::string& component, const std::string& msg) { log(LogLevel::ERROR, component, msg); }

    std::vector<LogEntry> recentEntries(std::size_t limit = 20) const;
    void clear();

private:
    Logger() = default;
    mutable std::mutex mutex_;
    bool console_output_ = false;
    LogLevel min_level_ = LogLevel::INFO;
    std::deque<LogEntry> history_;
    static constexpr std::size_t kMaxHistory = 500;
};

} // namespace mcmind
