#include "core/Logger.hpp"
#include "core/Types.hpp"

#include <iostream>

namespace mcmind {

namespace {
const char* levelToStr(LogLevel level) {
    switch (level) {
        case LogLevel::DEBUG: return "DEBUG";
        case LogLevel::INFO:  return "INFO";
        case LogLevel::WARN:  return "WARN";
        case LogLevel::ERROR: return "ERROR";
    }
    return "INFO";
}
} // namespace

Logger& Logger::instance() {
    static Logger inst;
    return inst;
}

void Logger::setConsoleOutput(bool enabled) {
    std::lock_guard<std::mutex> lock(mutex_);
    console_output_ = enabled;
}

void Logger::setMinLevel(LogLevel level) {
    std::lock_guard<std::mutex> lock(mutex_);
    min_level_ = level;
}

void Logger::log(LogLevel level, const std::string& component, const std::string& message) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (static_cast<int>(level) < static_cast<int>(min_level_)) {
        return;
    }
    LogEntry entry{nowEpochMs(), level, component, message};
    history_.push_back(entry);
    if (history_.size() > kMaxHistory) {
        history_.pop_front();
    }
    if (console_output_) {
        std::cerr << "[" << levelToStr(level) << "][" << component << "] " << message << "\n";
    }
}

std::vector<LogEntry> Logger::recentEntries(std::size_t limit) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<LogEntry> out;
    if (history_.empty() || limit == 0) return out;
    std::size_t start = history_.size() > limit ? history_.size() - limit : 0;
    for (std::size_t i = start; i < history_.size(); ++i) {
        out.push_back(history_[i]);
    }
    return out;
}

void Logger::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    history_.clear();
}

} // namespace mcmind
