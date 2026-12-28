#include "perception/WorldPerception.hpp"

#include <limits>

namespace mcmind {

WorldPerception::WorldPerception(int stale_after_sec) : stale_after_sec_(stale_after_sec) {}

void WorldPerception::refresh(const IMinecraftConnection& conn, int radius) {
    if (!conn.isConnected()) return;
    PlayerState ps = conn.getPlayerState();
    auto blocks = conn.getBlocksInRadius(radius);
    auto ents = conn.getNearbyEntities(radius);

    std::lock_guard<std::mutex> lock(mutex_);
    player_ = std::move(ps);
    entities_ = std::move(ents);
    for (const auto& b : blocks) {
        known_blocks_[b.pos] = b;
    }
}

void WorldPerception::markAllHistorical() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& [pos, ob] : known_blocks_) {
        if (ob.confidence == ObservationConfidence::CONFIRMED ||
            ob.confidence == ObservationConfidence::RECENT) {
            ob.confidence = ObservationConfidence::HISTORICAL;
        }
    }
}

ObservationConfidence WorldPerception::computeEffectiveConfidenceUnlocked(const ObservedBlock& ob, int64_t now_ms) const {
    if (ob.confidence == ObservationConfidence::HISTORICAL ||
        ob.confidence == ObservationConfidence::ESTIMATED ||
        ob.confidence == ObservationConfidence::UNKNOWN) {
        return ob.confidence;
    }
    int64_t age_ms = now_ms - ob.observed_epoch_ms;
    if (age_ms > static_cast<int64_t>(stale_after_sec_) * 1000LL) {
        return ObservationConfidence::HISTORICAL;
    }
    if (age_ms > 5000LL) {
        return ObservationConfidence::RECENT;
    }
    return ObservationConfidence::CONFIRMED;
}

PlayerState WorldPerception::playerState() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return player_;
}

ObservedBlock WorldPerception::getBlockObservation(const Vec3i& pos) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = known_blocks_.find(pos);
    if (it == known_blocks_.end()) {
        return ObservedBlock{pos, "unknown", ObservationConfidence::UNKNOWN, 0};
    }
    ObservedBlock copy = it->second;
    copy.confidence = computeEffectiveConfidenceUnlocked(copy, nowEpochMs());
    return copy;
}

std::vector<EntityInfo> WorldPerception::nearbyEntities() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return entities_;
}

std::optional<Vec3i> WorldPerception::findNearestBlock(const std::string& block_id, bool require_fresh) const {
    std::lock_guard<std::mutex> lock(mutex_);
    Vec3i p = player_.position.toBlockPos();
    int64_t now = nowEpochMs();
    double best_dist = std::numeric_limits<double>::max();
    std::optional<Vec3i> best;

    for (const auto& [pos, ob] : known_blocks_) {
        if (ob.block_id != block_id) continue;
        auto conf = computeEffectiveConfidenceUnlocked(ob, now);
        if (require_fresh && conf != ObservationConfidence::CONFIRMED && conf != ObservationConfidence::RECENT) {
            continue;
        }
        double d = p.euclidean(pos);
        if (d < best_dist) {
            best_dist = d;
            best = pos;
        }
    }
    return best;
}

void WorldPerception::recordWaypoint(const std::string& name, const Vec3i& pos) {
    std::lock_guard<std::mutex> lock(mutex_);
    waypoints_[name] = pos;
}

std::optional<Vec3i> WorldPerception::getWaypoint(const std::string& name) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = waypoints_.find(name);
    if (it == waypoints_.end()) return std::nullopt;
    return it->second;
}

std::map<std::string, Vec3i> WorldPerception::allWaypoints() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return waypoints_;
}

void WorldPerception::recordActionOutcome(const SkillResult& res) {
    std::lock_guard<std::mutex> lock(mutex_);
    recent_outcomes_.push_back(res);
    if (recent_outcomes_.size() > 25) recent_outcomes_.pop_front();
}

std::vector<SkillResult> WorldPerception::recentActionOutcomes(std::size_t limit) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<SkillResult> out;
    if (recent_outcomes_.empty()) return out;
    std::size_t start = recent_outcomes_.size() > limit ? recent_outcomes_.size() - limit : 0;
    for (std::size_t i = start; i < recent_outcomes_.size(); ++i) {
        out.push_back(recent_outcomes_[i]);
    }
    return out;
}

nlohmann::json WorldPerception::buildCompactObservationJson(const std::string& current_objective) const {
    std::lock_guard<std::mutex> lock(mutex_);
    int64_t now = nowEpochMs();
    Vec3i p = player_.position.toBlockPos();

    std::map<std::string, int> nearby_resource_counts;
    std::map<std::string, Vec3i> nearest_resources;
    std::map<std::string, double> nearest_dists;
    int hazard_count = 0;

    for (const auto& [pos, ob] : known_blocks_) {
        auto conf = computeEffectiveConfidenceUnlocked(ob, now);
        if (conf != ObservationConfidence::CONFIRMED && conf != ObservationConfidence::RECENT) continue;
        if (ob.block_id == "air" || ob.block_id == "grass_block" || ob.block_id == "dirt" || ob.block_id == "bedrock") {
            continue;
        }
        if (ob.block_id == "lava") {
            ++hazard_count;
            continue;
        }
        nearby_resource_counts[ob.block_id]++;
        double d = p.euclidean(pos);
        if (!nearest_dists.contains(ob.block_id) || d < nearest_dists[ob.block_id]) {
            nearest_dists[ob.block_id] = d;
            nearest_resources[ob.block_id] = pos;
        }
    }

    nlohmann::json resources_json = nlohmann::json::object();
    for (const auto& [id, cnt] : nearby_resource_counts) {
        resources_json[id] = {
            {"count", cnt},
            {"nearest", nearest_resources[id].toString()},
            {"confidence", "CONFIRMED"}
        };
    }

    nlohmann::json entities_json = nlohmann::json::array();
    for (const auto& e : entities_) {
        entities_json.push_back({
            {"type", e.type},
            {"pos", e.position.toBlockPos().toString()},
            {"hostile", e.hostile}
        });
    }

    nlohmann::json outcomes_json = nlohmann::json::array();
    std::size_t start = recent_outcomes_.size() > 5 ? recent_outcomes_.size() - 5 : 0;
    for (std::size_t i = start; i < recent_outcomes_.size(); ++i) {
        outcomes_json.push_back({
            {"skill", recent_outcomes_[i].skill},
            {"ok", recent_outcomes_[i].success},
            {"verified", recent_outcomes_[i].verified},
            {"msg", recent_outcomes_[i].message}
        });
    }

    return {
        {"observation_type", "structured_text_only"},
        {"objective", current_objective},
        {"player", {
            {"pos", p.toString()},
            {"health", player_.health},
            {"hunger", player_.hunger},
            {"dimension", player_.dimension},
            {"held_item", player_.held_item},
            {"armor", player_.equipped_armor},
            {"inventory", player_.inventory},
            {"world_time", player_.world_time},
            {"weather", player_.weather}
        }},
        {"nearby_resources", resources_json},
        {"nearby_hazards_lava_blocks", hazard_count},
        {"nearby_entities", entities_json},
        {"recent_actions", outcomes_json}
    };
}

} // namespace mcmind
