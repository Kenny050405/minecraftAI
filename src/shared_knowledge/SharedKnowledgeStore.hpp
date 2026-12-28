#pragma once

#include "core/Types.hpp"
#include "minecraft/KnowledgeBase.hpp"

#include <mutex>
#include <optional>
#include <sqlite3.h>
#include <string>
#include <vector>

namespace mcmind {

struct SharedKnowledgeEntry {
    std::string id;
    std::string content_hash;
    std::string minecraft_version;
    std::string category;
    std::string title;
    std::string summary;
    std::string evidence;
    KnowledgeStatus status = KnowledgeStatus::UNVERIFIED;
    double confidence = 0.0;
    int version_num = 1;
    int64_t created_at_ms = 0;
    int64_t last_verified_ms = 0;
};

struct KnowledgeRevision {
    int version_num = 1;
    std::string summary;
    KnowledgeStatus status = KnowledgeStatus::UNVERIFIED;
    double confidence = 0.0;
    int64_t changed_at_ms = 0;
    std::string change_reason;
};

struct SubmissionOutcome {
    bool accepted = false;
    bool duplicate = false;
    std::string knowledge_id;
    KnowledgeStatus status = KnowledgeStatus::REJECTED;
    std::string reason;
};

// Persistent SQLite3 database storing ONLY generalizable, non-personal Minecraft knowledge.
// Architecturally stores ZERO contributor identifiers and ZERO raw user conversations.
class SharedKnowledgeStore {
public:
    SharedKnowledgeStore(std::string sqlite_path, std::string central_postgres_dsn = "");
    ~SharedKnowledgeStore();

    SharedKnowledgeStore(const SharedKnowledgeStore&) = delete;
    SharedKnowledgeStore& operator=(const SharedKnowledgeStore&) = delete;

    bool open();
    void close();
    bool isOpen() const;

    bool isCrossInstallationSyncAvailable() const { return !central_postgres_dsn_.empty(); }
    std::string deploymentScopeDescription() const;

    // Validates privacy, injection resistance, deduplication, and optional KB consistency.
    // Newly submitted items ALWAYS enter as UNVERIFIED (never directly overwriting VERIFIED).
    SubmissionOutcome submitCandidate(const std::string& minecraft_version,
                                      const std::string& category,
                                      const std::string& title,
                                      const std::string& summary,
                                      const KnowledgeBase* optional_kb = nullptr);

    // Lifecycle transitions with full revision logging.
    bool transitionStatus(const std::string& id,
                          KnowledgeStatus new_status,
                          const std::string& evidence,
                          double confidence,
                          const std::string& reason);

    bool updateVerifiedEntry(const std::string& id,
                             const std::string& new_summary,
                             const std::string& new_evidence,
                             double new_confidence,
                             const std::string& reason);

    // Restores an earlier version from knowledge_revisions.
    bool rollbackToVersion(const std::string& id, int target_version, const std::string& reason);

    std::optional<SharedKnowledgeEntry> getById(const std::string& id) const;

    // Retrieves ONLY VERIFIED entries matching query keywords & version compatibility.
    std::vector<SharedKnowledgeEntry> retrieveVerified(const std::string& query,
                                                       const std::string& minecraft_version,
                                                       double min_confidence = 0.65,
                                                       std::size_t limit = 5) const;

    std::vector<SharedKnowledgeEntry> listByStatus(KnowledgeStatus status) const;
    std::vector<KnowledgeRevision> getRevisionHistory(const std::string& id) const;
    int countByStatus(KnowledgeStatus status) const;

private:
    bool initSchemaUnlocked();
    bool appendRevisionUnlocked(const std::string& id, int version_num, const std::string& summary,
                                KnowledgeStatus status, double confidence, const std::string& reason);
    static std::string computeContentHash(const std::string& mc_version, const std::string& category, const std::string& summary);
    static std::string generateKnowledgeId(const std::string& hash_hex);

    std::string sqlite_path_;
    std::string central_postgres_dsn_;
    mutable std::mutex mutex_;
    sqlite3* db_ = nullptr;
};

} // namespace mcmind
