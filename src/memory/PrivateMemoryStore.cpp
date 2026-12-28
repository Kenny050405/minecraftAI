#include "memory/PrivateMemoryStore.hpp"
#include "core/Types.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>

namespace mcmind {

PrivateMemoryStore::PrivateMemoryStore(std::string db_directory, std::string user_session_id, bool enabled)
    : db_directory_(std::move(db_directory)),
      user_session_id_(sanitizeId(user_session_id)),
      enabled_(enabled) {}

PrivateMemoryStore::~PrivateMemoryStore() {
    close();
}

std::string PrivateMemoryStore::sanitizeId(const std::string& raw) {
    std::string out;
    for (unsigned char c : raw) {
        if (std::isalnum(c) || c == '_' || c == '-') out.push_back(static_cast<char>(c));
    }
    return out.empty() ? "default_user" : out;
}

bool PrivateMemoryStore::open() {
    if (!enabled_) return true;
    std::lock_guard<std::mutex> lock(mutex_);
    if (db_) return true;

    namespace fs = std::filesystem;
    std::error_code ec;
    fs::create_directories(db_directory_, ec);
    fs::path db_path = fs::path(db_directory_) / ("private_" + user_session_id_ + ".db");

    if (sqlite3_open(db_path.c_str(), &db_) != SQLITE_OK) {
        if (db_) {
            sqlite3_close(db_);
            db_ = nullptr;
        }
        return false;
    }

    const char* ddl = R"SQL(
        PRAGMA journal_mode=WAL;
        CREATE TABLE IF NOT EXISTS preferences (
            key TEXT PRIMARY KEY,
            value TEXT NOT NULL,
            updated_at_ms INTEGER NOT NULL
        );
        CREATE TABLE IF NOT EXISTS chat_history (
            turn_id INTEGER PRIMARY KEY AUTOINCREMENT,
            role TEXT NOT NULL,
            content TEXT NOT NULL,
            created_at_ms INTEGER NOT NULL
        );
    )SQL";
    return sqlite3_exec(db_, ddl, nullptr, nullptr, nullptr) == SQLITE_OK;
}

void PrivateMemoryStore::close() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (db_) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
}

bool PrivateMemoryStore::setPreference(const std::string& key, const std::string& value) {
    if (!enabled_) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;
    const char* sql = "INSERT INTO preferences(key, value, updated_at_ms) VALUES(?, ?, ?) "
                      "ON CONFLICT(key) DO UPDATE SET value=excluded.value, updated_at_ms=excluded.updated_at_ms;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(stmt, 1, key.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, value.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 3, nowEpochMs());
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);
    return ok;
}

std::optional<std::string> PrivateMemoryStore::getPreference(const std::string& key) const {
    if (!enabled_) return std::nullopt;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return std::nullopt;
    const char* sql = "SELECT value FROM preferences WHERE key = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return std::nullopt;
    sqlite3_bind_text(stmt, 1, key.c_str(), -1, SQLITE_TRANSIENT);
    std::optional<std::string> out;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        out = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
    }
    sqlite3_finalize(stmt);
    return out;
}

std::map<std::string, std::string> PrivateMemoryStore::allPreferences() const {
    std::map<std::string, std::string> out;
    if (!enabled_) return out;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return out;
    const char* sql = "SELECT key, value FROM preferences ORDER BY key ASC;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return out;
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        out[reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0))] =
            reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
    }
    sqlite3_finalize(stmt);
    return out;
}

bool PrivateMemoryStore::appendChatTurn(const std::string& role, const std::string& content) {
    if (!enabled_) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;
    const char* sql = "INSERT INTO chat_history(role, content, created_at_ms) VALUES(?, ?, ?);";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(stmt, 1, role.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, content.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 3, nowEpochMs());
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);
    return ok;
}

std::vector<std::pair<std::string, std::string>> PrivateMemoryStore::recentChatTurns(std::size_t limit) const {
    std::vector<std::pair<std::string, std::string>> out;
    if (!enabled_) return out;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return out;
    const char* sql = "SELECT role, content FROM chat_history ORDER BY turn_id DESC LIMIT ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_int(stmt, 1, static_cast<int>(limit));
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        out.emplace_back(reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0)),
                         reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1)));
    }
    sqlite3_finalize(stmt);
    std::reverse(out.begin(), out.end());
    return out;
}

} // namespace mcmind
