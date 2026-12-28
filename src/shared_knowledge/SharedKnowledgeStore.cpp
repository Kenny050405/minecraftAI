#include "shared_knowledge/SharedKnowledgeStore.hpp"
#include "shared_knowledge/PrivacyFilter.hpp"
#include "shared_knowledge/InjectionGuard.hpp"
#include "core/Logger.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <iomanip>
#include <regex>
#include <sstream>

namespace mcmind {

namespace {
std::string toLowerTrim(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    bool prev_space = true;
    for (unsigned char c : s) {
        if (std::isspace(c)) {
            if (!prev_space) {
                out.push_back(' ');
                prev_space = true;
            }
        } else {
            out.push_back(static_cast<char>(std::tolower(c)));
            prev_space = false;
        }
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

uint64_t fnv1a64(const std::string& s) {
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    return h;
}

std::vector<std::string> tokenizeWords(const std::string& s) {
    std::string lower = toLowerTrim(s);
    std::vector<std::string> words;
    std::string cur;
    for (unsigned char c : lower) {
        if (std::isalnum(c) || c == '_') {
            cur.push_back(static_cast<char>(c));
        } else if (!cur.empty()) {
            if (cur.size() >= 3) words.push_back(cur);
            cur.clear();
        }
    }
    if (cur.size() >= 3) words.push_back(cur);
    return words;
}

// Sanity-checks obvious contradictions against verified Minecraft KnowledgeBase rules.
std::optional<std::string> checkKnowledgeBaseContradiction(const std::string& summary, const KnowledgeBase* kb) {
    if (!kb) return std::nullopt;
    std::string lower = toLowerTrim(summary);
    // Reject demonstrably false iron_ore wooden pickaxe claim
    if (lower.find("wooden pickaxe") != std::string::npos &&
        lower.find("mine iron ore") != std::string::npos &&
        lower.find("cannot") == std::string::npos &&
        lower.find("can't") == std::string::npos &&
        lower.find("not") == std::string::npos) {
        if (!kb->canMineBlock("iron_ore", "wooden_pickaxe")) {
            return "Contradicts verified Minecraft " + kb->version() + " mechanics: iron_ore requires stone_pickaxe or better.";
        }
    }
    // Reject false diamond_ore stone pickaxe claim
    if (lower.find("stone pickaxe") != std::string::npos &&
        lower.find("mine diamond ore") != std::string::npos &&
        lower.find("cannot") == std::string::npos &&
        lower.find("can't") == std::string::npos &&
        lower.find("not") == std::string::npos) {
        if (!kb->canMineBlock("diamond_ore", "stone_pickaxe")) {
            return "Contradicts verified Minecraft " + kb->version() + " mechanics: diamond_ore requires iron_pickaxe or better.";
        }
    }
    return std::nullopt;
}
} // namespace

SharedKnowledgeStore::SharedKnowledgeStore(std::string sqlite_path, std::string central_postgres_dsn)
    : sqlite_path_(std::move(sqlite_path)), central_postgres_dsn_(std::move(central_postgres_dsn)) {}

SharedKnowledgeStore::~SharedKnowledgeStore() {
    close();
}

bool SharedKnowledgeStore::open() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (db_) return true;

    namespace fs = std::filesystem;
    fs::path p(sqlite_path_);
    if (p.has_parent_path()) {
        std::error_code ec;
        fs::create_directories(p.parent_path(), ec);
    }

    if (sqlite3_open(sqlite_path_.c_str(), &db_) != SQLITE_OK) {
        Logger::instance().error("SharedKnowledgeStore", "sqlite3_open failed: " + std::string(db_ ? sqlite3_errmsg(db_) : "null"));
        if (db_) {
            sqlite3_close(db_);
            db_ = nullptr;
        }
        return false;
    }

    sqlite3_exec(db_, "PRAGMA journal_mode=WAL;", nullptr, nullptr, nullptr);
    sqlite3_exec(db_, "PRAGMA foreign_keys=ON;", nullptr, nullptr, nullptr);
    return initSchemaUnlocked();
}

void SharedKnowledgeStore::close() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (db_) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
}

bool SharedKnowledgeStore::isOpen() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return db_ != nullptr;
}

std::string SharedKnowledgeStore::deploymentScopeDescription() const {
    if (isCrossInstallationSyncAvailable()) {
        return "Local SQLite + Central PostgreSQL sync configured (cross-installation sharing enabled).";
    }
    return "Local SQLite persistent shared database (cross-session/multi-user on this host enabled; cross-installation central PostgreSQL service NOT configured).";
}

bool SharedKnowledgeStore::initSchemaUnlocked() {
    const char* ddl = R"SQL(
        CREATE TABLE IF NOT EXISTS knowledge_entries (
            id TEXT PRIMARY KEY,
            content_hash TEXT UNIQUE NOT NULL,
            minecraft_version TEXT NOT NULL,
            category TEXT NOT NULL,
            title TEXT NOT NULL,
            summary TEXT NOT NULL,
            evidence TEXT NOT NULL,
            status TEXT NOT NULL,
            confidence REAL NOT NULL,
            version_num INTEGER NOT NULL,
            created_at_ms INTEGER NOT NULL,
            last_verified_ms INTEGER NOT NULL
        );
        CREATE TABLE IF NOT EXISTS knowledge_revisions (
            rev_id INTEGER PRIMARY KEY AUTOINCREMENT,
            knowledge_id TEXT NOT NULL,
            version_num INTEGER NOT NULL,
            summary TEXT NOT NULL,
            status TEXT NOT NULL,
            confidence REAL NOT NULL,
            changed_at_ms INTEGER NOT NULL,
            change_reason TEXT NOT NULL,
            FOREIGN KEY (knowledge_id) REFERENCES knowledge_entries(id)
        );
        CREATE INDEX IF NOT EXISTS idx_knowledge_status_ver ON knowledge_entries(status, minecraft_version);
    )SQL";
    char* err = nullptr;
    int rc = sqlite3_exec(db_, ddl, nullptr, nullptr, &err);
    if (rc != SQLITE_OK) {
        Logger::instance().error("SharedKnowledgeStore", std::string("Schema init failed: ") + (err ? err : ""));
        sqlite3_free(err);
        return false;
    }
    return true;
}

std::string SharedKnowledgeStore::computeContentHash(const std::string& mc_version, const std::string& category, const std::string& summary) {
    std::string normalized = toLowerTrim(mc_version) + "|" + toLowerTrim(category) + "|" + toLowerTrim(summary);
    uint64_t h1 = fnv1a64(normalized);
    uint64_t h2 = fnv1a64(normalized + "#mcmind");
    std::ostringstream oss;
    oss << std::hex << std::setfill('0') << std::setw(16) << h1 << std::setw(16) << h2;
    return oss.str();
}

std::string SharedKnowledgeStore::generateKnowledgeId(const std::string& hash_hex) {
    return "mck_" + hash_hex.substr(0, 12);
}

bool SharedKnowledgeStore::appendRevisionUnlocked(const std::string& id, int version_num, const std::string& summary,
                                                  KnowledgeStatus status, double confidence, const std::string& reason) {
    const char* sql = "INSERT INTO knowledge_revisions(knowledge_id, version_num, summary, status, confidence, changed_at_ms, change_reason) "
                      "VALUES(?, ?, ?, ?, ?, ?, ?);";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    std::string st_str = toString(status);
    sqlite3_bind_text(stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 2, version_num);
    sqlite3_bind_text(stmt, 3, summary.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, st_str.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_double(stmt, 5, confidence);
    sqlite3_bind_int64(stmt, 6, nowEpochMs());
    sqlite3_bind_text(stmt, 7, reason.c_str(), -1, SQLITE_TRANSIENT);
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);
    return ok;
}

SubmissionOutcome SharedKnowledgeStore::submitCandidate(const std::string& minecraft_version,
                                                        const std::string& category,
                                                        const std::string& title,
                                                        const std::string& summary,
                                                        const KnowledgeBase* optional_kb) {
    // 1. Strict privacy check on title + summary
    auto priv_title = PrivacyFilter::inspect(title);
    auto priv_sum = PrivacyFilter::inspect(summary);
    if (!priv_title.safe || !priv_sum.safe) {
        std::string reason = "Rejected by PrivacyFilter: ";
        for (const auto& v : priv_title.violations) reason += v + "; ";
        for (const auto& v : priv_sum.violations) reason += v + "; ";
        return {false, false, "", KnowledgeStatus::REJECTED, reason};
    }

    // 2. Strict memory-poisoning / injection guard
    auto inj_title = InjectionGuard::inspect(title);
    auto inj_sum = InjectionGuard::inspect(summary);
    if (!inj_title.safe || !inj_sum.safe) {
        std::string reason = "Rejected by InjectionGuard: ";
        for (const auto& f : inj_title.flags) reason += f + "; ";
        for (const auto& f : inj_sum.flags) reason += f + "; ";
        return {false, false, "", KnowledgeStatus::REJECTED, reason};
    }

    // 3. Technical game-mechanics consistency check
    if (auto contradiction = checkKnowledgeBaseContradiction(summary, optional_kb)) {
        return {false, false, "", KnowledgeStatus::REJECTED, *contradiction};
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) {
        return {false, false, "", KnowledgeStatus::REJECTED, "SharedKnowledgeStore database is not open."};
    }

    std::string hash = computeContentHash(minecraft_version, category, summary);

    // 4. Deduplication check
    {
        const char* dup_sql = "SELECT id, status FROM knowledge_entries WHERE content_hash = ?;";
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, dup_sql, -1, &stmt, nullptr) == SQLITE_OK) {
            sqlite3_bind_text(stmt, 1, hash.c_str(), -1, SQLITE_TRANSIENT);
            if (sqlite3_step(stmt) == SQLITE_ROW) {
                std::string existing_id = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
                std::string existing_st = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
                sqlite3_finalize(stmt);
                return {false, true, existing_id,
                        parseKnowledgeStatus(existing_st).value_or(KnowledgeStatus::UNVERIFIED),
                        "Duplicate knowledge entry already exists (" + existing_id + ")."};
            }
            sqlite3_finalize(stmt);
        }
    }

    // 5. Insert as UNVERIFIED candidate (never auto-promoted without validation)
    std::string id = generateKnowledgeId(hash);
    int64_t now = nowEpochMs();
    const char* ins_sql =
        "INSERT INTO knowledge_entries(id, content_hash, minecraft_version, category, title, summary, evidence, status, confidence, version_num, created_at_ms, last_verified_ms) "
        "VALUES(?, ?, ?, ?, ?, ?, '', 'UNVERIFIED', 0.2, 1, ?, 0);";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, ins_sql, -1, &stmt, nullptr) != SQLITE_OK) {
        return {false, false, "", KnowledgeStatus::REJECTED, "SQLite prepare failed"};
    }
    sqlite3_bind_text(stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, hash.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, minecraft_version.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, category.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, title.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 6, summary.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 7, now);

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        return {false, false, "", KnowledgeStatus::REJECTED, "Failed inserting candidate record."};
    }

    appendRevisionUnlocked(id, 1, summary, KnowledgeStatus::UNVERIFIED, 0.2, "Initial candidate submitted (anonymized, PII/injection checked)");
    return {true, false, id, KnowledgeStatus::UNVERIFIED, "Accepted as UNVERIFIED candidate pending validation."};
}

bool SharedKnowledgeStore::transitionStatus(const std::string& id,
                                            KnowledgeStatus new_status,
                                            const std::string& evidence,
                                            double confidence,
                                            const std::string& reason) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;

    std::string cur_summary;
    int cur_ver = 0;
    {
        const char* sel = "SELECT summary, version_num FROM knowledge_entries WHERE id = ?;";
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, sel, -1, &stmt, nullptr) != SQLITE_OK) return false;
        sqlite3_bind_text(stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(stmt) != SQLITE_ROW) {
            sqlite3_finalize(stmt);
            return false;
        }
        cur_summary = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
        cur_ver = sqlite3_column_int(stmt, 1);
        sqlite3_finalize(stmt);
    }

    int next_ver = cur_ver + 1;
    int64_t verified_ts = (new_status == KnowledgeStatus::VERIFIED) ? nowEpochMs() : 0;
    const char* upd =
        "UPDATE knowledge_entries SET status = ?, evidence = ?, confidence = ?, version_num = ?, "
        "last_verified_ms = CASE WHEN ? > 0 THEN ? ELSE last_verified_ms END WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, upd, -1, &stmt, nullptr) != SQLITE_OK) return false;
    std::string st_str = toString(new_status);
    sqlite3_bind_text(stmt, 1, st_str.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, evidence.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_double(stmt, 3, confidence);
    sqlite3_bind_int(stmt, 4, next_ver);
    sqlite3_bind_int64(stmt, 5, verified_ts);
    sqlite3_bind_int64(stmt, 6, verified_ts);
    sqlite3_bind_text(stmt, 7, id.c_str(), -1, SQLITE_TRANSIENT);
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);
    if (ok) {
        appendRevisionUnlocked(id, next_ver, cur_summary, new_status, confidence, reason);
    }
    return ok;
}

bool SharedKnowledgeStore::updateVerifiedEntry(const std::string& id,
                                               const std::string& new_summary,
                                               const std::string& new_evidence,
                                               double new_confidence,
                                               const std::string& reason) {
    if (!PrivacyFilter::inspect(new_summary).safe || !InjectionGuard::inspect(new_summary).safe) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;

    int cur_ver = 0;
    std::string status_str;
    {
        const char* sel = "SELECT version_num, status FROM knowledge_entries WHERE id = ?;";
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, sel, -1, &stmt, nullptr) != SQLITE_OK) return false;
        sqlite3_bind_text(stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(stmt) != SQLITE_ROW) {
            sqlite3_finalize(stmt);
            return false;
        }
        cur_ver = sqlite3_column_int(stmt, 0);
        status_str = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        sqlite3_finalize(stmt);
    }

    int next_ver = cur_ver + 1;
    const char* upd = "UPDATE knowledge_entries SET summary = ?, evidence = ?, confidence = ?, version_num = ?, last_verified_ms = ? WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, upd, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(stmt, 1, new_summary.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, new_evidence.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_double(stmt, 3, new_confidence);
    sqlite3_bind_int(stmt, 4, next_ver);
    sqlite3_bind_int64(stmt, 5, nowEpochMs());
    sqlite3_bind_text(stmt, 6, id.c_str(), -1, SQLITE_TRANSIENT);
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);
    if (ok) {
        appendRevisionUnlocked(id, next_ver, new_summary, parseKnowledgeStatus(status_str).value_or(KnowledgeStatus::VERIFIED), new_confidence, reason);
    }
    return ok;
}

bool SharedKnowledgeStore::rollbackToVersion(const std::string& id, int target_version, const std::string& reason) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;

    std::string target_summary;
    std::string target_status;
    double target_conf = 0.0;
    {
        const char* sel = "SELECT summary, status, confidence FROM knowledge_revisions WHERE knowledge_id = ? AND version_num = ? ORDER BY rev_id DESC LIMIT 1;";
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, sel, -1, &stmt, nullptr) != SQLITE_OK) return false;
        sqlite3_bind_text(stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(stmt, 2, target_version);
        if (sqlite3_step(stmt) != SQLITE_ROW) {
            sqlite3_finalize(stmt);
            return false;
        }
        target_summary = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
        target_status = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        target_conf = sqlite3_column_double(stmt, 2);
        sqlite3_finalize(stmt);
    }

    int cur_ver = 0;
    {
        const char* sel = "SELECT version_num FROM knowledge_entries WHERE id = ?;";
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, sel, -1, &stmt, nullptr) != SQLITE_OK) return false;
        sqlite3_bind_text(stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(stmt) != SQLITE_ROW) {
            sqlite3_finalize(stmt);
            return false;
        }
        cur_ver = sqlite3_column_int(stmt, 0);
        sqlite3_finalize(stmt);
    }

    int next_ver = cur_ver + 1;
    const char* upd = "UPDATE knowledge_entries SET summary = ?, status = ?, confidence = ?, version_num = ? WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, upd, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(stmt, 1, target_summary.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, target_status.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_double(stmt, 3, target_conf);
    sqlite3_bind_int(stmt, 4, next_ver);
    sqlite3_bind_text(stmt, 5, id.c_str(), -1, SQLITE_TRANSIENT);
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);
    if (ok) {
        appendRevisionUnlocked(id, next_ver, target_summary,
                               parseKnowledgeStatus(target_status).value_or(KnowledgeStatus::VERIFIED),
                               target_conf, "Rollback to v" + std::to_string(target_version) + ": " + reason);
    }
    return ok;
}

namespace {
SharedKnowledgeEntry readEntryRow(sqlite3_stmt* stmt) {
    SharedKnowledgeEntry e;
    e.id = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
    e.content_hash = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
    e.minecraft_version = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
    e.category = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
    e.title = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
    e.summary = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
    e.evidence = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 6));
    e.status = parseKnowledgeStatus(reinterpret_cast<const char*>(sqlite3_column_text(stmt, 7))).value_or(KnowledgeStatus::UNVERIFIED);
    e.confidence = sqlite3_column_double(stmt, 8);
    e.version_num = sqlite3_column_int(stmt, 9);
    e.created_at_ms = sqlite3_column_int64(stmt, 10);
    e.last_verified_ms = sqlite3_column_int64(stmt, 11);
    return e;
}
} // namespace

std::optional<SharedKnowledgeEntry> SharedKnowledgeStore::getById(const std::string& id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return std::nullopt;
    const char* sql = "SELECT id, content_hash, minecraft_version, category, title, summary, evidence, status, confidence, version_num, created_at_ms, last_verified_ms "
                      "FROM knowledge_entries WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return std::nullopt;
    sqlite3_bind_text(stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
    std::optional<SharedKnowledgeEntry> out;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        out = readEntryRow(stmt);
    }
    sqlite3_finalize(stmt);
    return out;
}

std::vector<SharedKnowledgeEntry> SharedKnowledgeStore::retrieveVerified(const std::string& query,
                                                                         const std::string& minecraft_version,
                                                                         double min_confidence,
                                                                         std::size_t limit) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<SharedKnowledgeEntry> results;
    if (!db_) return results;

    const char* sql =
        "SELECT id, content_hash, minecraft_version, category, title, summary, evidence, status, confidence, version_num, created_at_ms, last_verified_ms "
        "FROM knowledge_entries WHERE status = 'VERIFIED' AND confidence >= ? AND (minecraft_version = ? OR minecraft_version = 'any');";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return results;
    sqlite3_bind_double(stmt, 1, min_confidence);
    sqlite3_bind_text(stmt, 2, minecraft_version.c_str(), -1, SQLITE_TRANSIENT);

    auto q_words = tokenizeWords(query);
    std::vector<std::pair<double, SharedKnowledgeEntry>> scored;

    while (sqlite3_step(stmt) == SQLITE_ROW) {
        auto e = readEntryRow(stmt);
        std::string haystack = toLowerTrim(e.category + " " + e.title + " " + e.summary);
        int hits = 0;
        for (const auto& w : q_words) {
            if (haystack.find(w) != std::string::npos) ++hits;
        }
        if (q_words.empty() || hits > 0) {
            double score = static_cast<double>(hits) + e.confidence;
            scored.emplace_back(score, std::move(e));
        }
    }
    sqlite3_finalize(stmt);

    std::sort(scored.begin(), scored.end(), [](const auto& a, const auto& b) {
        return a.first > b.first;
    });
    for (std::size_t i = 0; i < std::min(limit, scored.size()); ++i) {
        results.push_back(std::move(scored[i].second));
    }
    return results;
}

std::vector<SharedKnowledgeEntry> SharedKnowledgeStore::listByStatus(KnowledgeStatus status) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<SharedKnowledgeEntry> out;
    if (!db_) return out;
    const char* sql =
        "SELECT id, content_hash, minecraft_version, category, title, summary, evidence, status, confidence, version_num, created_at_ms, last_verified_ms "
        "FROM knowledge_entries WHERE status = ? ORDER BY created_at_ms DESC;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return out;
    std::string st = toString(status);
    sqlite3_bind_text(stmt, 1, st.c_str(), -1, SQLITE_TRANSIENT);
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        out.push_back(readEntryRow(stmt));
    }
    sqlite3_finalize(stmt);
    return out;
}

std::vector<KnowledgeRevision> SharedKnowledgeStore::getRevisionHistory(const std::string& id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<KnowledgeRevision> out;
    if (!db_) return out;
    const char* sql = "SELECT version_num, summary, status, confidence, changed_at_ms, change_reason "
                      "FROM knowledge_revisions WHERE knowledge_id = ? ORDER BY rev_id ASC;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_text(stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        KnowledgeRevision r;
        r.version_num = sqlite3_column_int(stmt, 0);
        r.summary = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        r.status = parseKnowledgeStatus(reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2))).value_or(KnowledgeStatus::UNVERIFIED);
        r.confidence = sqlite3_column_double(stmt, 3);
        r.changed_at_ms = sqlite3_column_int64(stmt, 4);
        r.change_reason = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
        out.push_back(std::move(r));
    }
    sqlite3_finalize(stmt);
    return out;
}

int SharedKnowledgeStore::countByStatus(KnowledgeStatus status) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return 0;
    const char* sql = "SELECT COUNT(*) FROM knowledge_entries WHERE status = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return 0;
    std::string st = toString(status);
    sqlite3_bind_text(stmt, 1, st.c_str(), -1, SQLITE_TRANSIENT);
    int cnt = 0;
    if (sqlite3_step(stmt) == SQLITE_ROW) cnt = sqlite3_column_int(stmt, 0);
    sqlite3_finalize(stmt);
    return cnt;
}

} // namespace mcmind
