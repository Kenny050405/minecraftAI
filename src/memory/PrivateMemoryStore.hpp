#pragma once

#include <map>
#include <mutex>
#include <optional>
#include <sqlite3.h>
#include <string>
#include <vector>

namespace mcmind {

// Strictly per-user isolated SQLite database. Never shared across users or exported to global memory.
class PrivateMemoryStore {
public:
    PrivateMemoryStore(std::string db_directory, std::string user_session_id, bool enabled = true);
    ~PrivateMemoryStore();

    PrivateMemoryStore(const PrivateMemoryStore&) = delete;
    PrivateMemoryStore& operator=(const PrivateMemoryStore&) = delete;

    bool open();
    void close();
    bool isEnabled() const { return enabled_; }
    const std::string& userSessionId() const { return user_session_id_; }

    bool setPreference(const std::string& key, const std::string& value);
    std::optional<std::string> getPreference(const std::string& key) const;
    std::map<std::string, std::string> allPreferences() const;

    bool appendChatTurn(const std::string& role, const std::string& content);
    std::vector<std::pair<std::string, std::string>> recentChatTurns(std::size_t limit = 12) const;

private:
    static std::string sanitizeId(const std::string& raw);

    std::string db_directory_;
    std::string user_session_id_;
    bool enabled_ = true;
    mutable std::mutex mutex_;
    sqlite3* db_ = nullptr;
};

} // namespace mcmind
