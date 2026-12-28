#pragma once

#include "core/Types.hpp"
#include "networking/IMinecraftConnection.hpp"

#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace mcmind {

class WorldPerception {
public:
    explicit WorldPerception(int stale_after_sec = 30);

    // Refreshes confirmed observations directly from the active connection.
    void refresh(const IMinecraftConnection& conn, int radius = 16);

    // Marks all previously CONFIRMED/RECENT observations as HISTORICAL (e.g., after restart/reconnection).
    void markAllHistorical();

    PlayerState playerState() const;
    ObservedBlock getBlockObservation(const Vec3i& pos) const;
    std::vector<EntityInfo> nearbyEntities() const;

    // Finds the nearest confirmed/recent block of a given type.
    std::optional<Vec3i> findNearestBlock(const std::string& block_id,
                                          bool require_fresh = true) const;

    void recordWaypoint(const std::string& name, const Vec3i& pos);
    std::optional<Vec3i> getWaypoint(const std::string& name) const;
    std::map<std::string, Vec3i> allWaypoints() const;

    void recordActionOutcome(const SkillResult& res);
    std::vector<SkillResult> recentActionOutcomes(std::size_t limit = 8) const;

    // Builds compact, strictly text-only JSON summary for Qwen3.5-9B reasoning.
    nlohmann::json buildCompactObservationJson(const std::string& current_objective) const;

private:
    ObservationConfidence computeEffectiveConfidenceUnlocked(const ObservedBlock& ob, int64_t now_ms) const;

    int stale_after_sec_;
    mutable std::mutex mutex_;
    PlayerState player_;
    std::unordered_map<Vec3i, ObservedBlock, Vec3iHash> known_blocks_;
    std::vector<EntityInfo> entities_;
    std::map<std::string, Vec3i> waypoints_;
    std::deque<SkillResult> recent_outcomes_;
};

} // namespace mcmind
