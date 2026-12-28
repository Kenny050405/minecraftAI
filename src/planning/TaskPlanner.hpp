#pragma once

#include "core/Types.hpp"
#include "minecraft/KnowledgeBase.hpp"
#include "perception/WorldPerception.hpp"

#include <string>
#include <vector>
#include <nlohmann/json.hpp>

namespace mcmind {

struct PlanStep {
    std::string description;
    SkillProposal proposal;
    bool completed = false;
    bool verified = false;
    int attempts = 0;
};

struct ObjectivePlan {
    std::string objective_text;
    std::string objective_type; // "iron_armor", "starter_base", "gather_resource", "explore", "return_base"
    std::vector<PlanStep> steps;
    std::size_t current_index = 0;
    bool finished = false;
    bool succeeded = false;
    std::string summary;

    nlohmann::json toJson() const;
    static std::optional<ObjectivePlan> fromJson(const nlohmann::json& j);
};

class TaskPlanner {
public:
    explicit TaskPlanner(const KnowledgeBase& kb);

    // Builds an explicit multi-step dependency plan grounded in actual inventory & world perception.
    ObjectivePlan buildPlan(const std::string& objective_text,
                            const WorldPerception& perception) const;

    static bool saveCheckpoint(const ObjectivePlan& plan, const std::string& path);
    static std::optional<ObjectivePlan> loadCheckpoint(const std::string& path);

private:
    ObjectivePlan planFullIronArmor(const std::string& text, const PlayerState& ps) const;
    ObjectivePlan planStarterBase(const std::string& text, const WorldPerception& perception) const;
    ObjectivePlan planGatherResource(const std::string& text, const std::string& item, int count, const PlayerState& ps) const;

    const KnowledgeBase& kb_;
};

} // namespace mcmind
