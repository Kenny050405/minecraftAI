#pragma once

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace mcmind {

struct Vec3i {
    int x = 0;
    int y = 0;
    int z = 0;

    bool operator==(const Vec3i& other) const = default;
    bool operator<(const Vec3i& other) const {
        if (x != other.x) return x < other.x;
        if (y != other.y) return y < other.y;
        return z < other.z;
    }

    int manhattan(const Vec3i& o) const {
        return std::abs(x - o.x) + std::abs(y - o.y) + std::abs(z - o.z);
    }

    double euclidean(const Vec3i& o) const {
        double dx = static_cast<double>(x - o.x);
        double dy = static_cast<double>(y - o.y);
        double dz = static_cast<double>(z - o.z);
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }

    std::string toString() const {
        std::string out;
        out.reserve(32);
        out.push_back('(');
        out.append(std::to_string(x));
        out.push_back(',');
        out.append(std::to_string(y));
        out.push_back(',');
        out.append(std::to_string(z));
        out.push_back(')');
        return out;
    }
};

struct Vec3iHash {
    std::size_t operator()(const Vec3i& v) const noexcept {
        std::size_t h1 = std::hash<int>{}(v.x);
        std::size_t h2 = std::hash<int>{}(v.y);
        std::size_t h3 = std::hash<int>{}(v.z);
        return h1 ^ (h2 * 2654435761u) ^ (h3 * 2246822519u);
    }
};

struct Vec3d {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;

    Vec3i toBlockPos() const {
        return Vec3i{
            static_cast<int>(std::floor(x)),
            static_cast<int>(std::floor(y)),
            static_cast<int>(std::floor(z))
        };
    }
};

enum class ObservationConfidence {
    CONFIRMED,
    RECENT,
    HISTORICAL,
    ESTIMATED,
    UNKNOWN
};

inline std::string toString(ObservationConfidence c) {
    switch (c) {
        case ObservationConfidence::CONFIRMED: return "CONFIRMED";
        case ObservationConfidence::RECENT: return "RECENT";
        case ObservationConfidence::HISTORICAL: return "HISTORICAL";
        case ObservationConfidence::ESTIMATED: return "ESTIMATED";
        case ObservationConfidence::UNKNOWN: return "UNKNOWN";
    }
    return "UNKNOWN";
}

enum class KnowledgeStatus {
    UNVERIFIED,
    TESTING,
    VERIFIED,
    DEPRECATED,
    REJECTED
};

inline std::string toString(KnowledgeStatus s) {
    switch (s) {
        case KnowledgeStatus::UNVERIFIED: return "UNVERIFIED";
        case KnowledgeStatus::TESTING: return "TESTING";
        case KnowledgeStatus::VERIFIED: return "VERIFIED";
        case KnowledgeStatus::DEPRECATED: return "DEPRECATED";
        case KnowledgeStatus::REJECTED: return "REJECTED";
    }
    return "UNVERIFIED";
}

inline std::optional<KnowledgeStatus> parseKnowledgeStatus(const std::string& s) {
    if (s == "UNVERIFIED") return KnowledgeStatus::UNVERIFIED;
    if (s == "TESTING") return KnowledgeStatus::TESTING;
    if (s == "VERIFIED") return KnowledgeStatus::VERIFIED;
    if (s == "DEPRECATED") return KnowledgeStatus::DEPRECATED;
    if (s == "REJECTED") return KnowledgeStatus::REJECTED;
    return std::nullopt;
}

enum class InferenceMode {
    CHAT,
    MINECRAFT,
    HYBRID
};

inline std::string toString(InferenceMode m) {
    switch (m) {
        case InferenceMode::CHAT: return "CHAT";
        case InferenceMode::MINECRAFT: return "MINECRAFT";
        case InferenceMode::HYBRID: return "HYBRID";
    }
    return "CHAT";
}

enum class UserIntent {
    ORDINARY_CHAT,
    MINECRAFT_QUESTION,
    STATUS_QUERY,
    NEW_OBJECTIVE,
    MODIFY_OBJECTIVE,
    PAUSE_STOP,
    RESUME,
    REMEMBER_PRIVATE,
    CONTRIBUTE_GLOBAL
};

inline std::string toString(UserIntent i) {
    switch (i) {
        case UserIntent::ORDINARY_CHAT: return "ORDINARY_CHAT";
        case UserIntent::MINECRAFT_QUESTION: return "MINECRAFT_QUESTION";
        case UserIntent::STATUS_QUERY: return "STATUS_QUERY";
        case UserIntent::NEW_OBJECTIVE: return "NEW_OBJECTIVE";
        case UserIntent::MODIFY_OBJECTIVE: return "MODIFY_OBJECTIVE";
        case UserIntent::PAUSE_STOP: return "PAUSE_STOP";
        case UserIntent::RESUME: return "RESUME";
        case UserIntent::REMEMBER_PRIVATE: return "REMEMBER_PRIVATE";
        case UserIntent::CONTRIBUTE_GLOBAL: return "CONTRIBUTE_GLOBAL";
    }
    return "ORDINARY_CHAT";
}

struct ItemStack {
    std::string id;
    int count = 0;
    int durability = -1; // -1 if non-damageable
};

struct PlayerState {
    Vec3d position{0.0, 64.0, 0.0};
    float yaw = 0.0f;
    float pitch = 0.0f;
    bool on_ground = true;
    bool in_water = false;
    double health = 20.0;
    int hunger = 20;
    int xp_level = 0;
    std::string dimension = "minecraft:overworld";
    std::string held_item = "none";
    std::map<std::string, std::string> equipped_armor; // head, chest, legs, feet
    std::map<std::string, int> inventory;              // item_id -> total count
    std::vector<std::string> active_effects;
    int64_t world_time = 1000;
    std::string weather = "clear";
    int light_level = 15;
};

struct EntityInfo {
    std::string id;
    std::string type; // e.g., zombie, villager, cow, iron_golem
    Vec3d position;
    double health = 20.0;
    bool hostile = false;
};

struct ObservedBlock {
    Vec3i pos;
    std::string block_id = "air";
    ObservationConfidence confidence = ObservationConfidence::UNKNOWN;
    int64_t observed_epoch_ms = 0;
};

struct SkillProposal {
    std::string skill;
    nlohmann::json args = nlohmann::json::object();
    std::string reason;
};

struct SkillResult {
    bool success = false;
    bool verified = false;
    std::string skill;
    std::string message;
    std::string failure_code;
    nlohmann::json details = nlohmann::json::object();
};

class CancellationToken {
public:
    CancellationToken() : cancelled_(std::make_shared<std::atomic<bool>>(false)) {}
    void cancel() { cancelled_->store(true, std::memory_order_release); }
    void reset() { cancelled_->store(false, std::memory_order_release); }
    bool isCancelled() const { return cancelled_->load(std::memory_order_acquire); }

private:
    std::shared_ptr<std::atomic<bool>> cancelled_;
};

inline int64_t nowEpochMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

} // namespace mcmind
