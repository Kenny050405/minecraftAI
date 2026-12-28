#pragma once

#include "core/Config.hpp"
#include "core/Types.hpp"
#include "minecraft/KnowledgeBase.hpp"
#include "networking/IMinecraftConnection.hpp"
#include "perception/WorldPerception.hpp"

#include <string>
#include <vector>

namespace mcmind {

struct BlueprintPlacement {
    Vec3i offset;
    std::string block;
};

class SkillEngine {
public:
    SkillEngine(IMinecraftConnection& conn,
                WorldPerception& perception,
                const KnowledgeBase& kb,
                AgentConfig agent_cfg);

    // Validates and executes any skill from the strict ActionSchema.
    SkillResult execute(const SkillProposal& proposal, const CancellationToken& cancel);

    // Typed C++ skill methods with preconditions, verification, and failure recovery.
    SkillResult moveTo(const Vec3i& goal, int tolerance, const CancellationToken& cancel);
    SkillResult mineBlock(const Vec3i& target, const CancellationToken& cancel);
    SkillResult collectResource(const std::string& item_id, int target_total_count, const CancellationToken& cancel);
    SkillResult ensureStationNearby(const std::string& station_block, const CancellationToken& cancel);
    SkillResult craftItem(const std::string& item_id, int count, const CancellationToken& cancel);
    SkillResult smeltItem(const std::string& output_item, int count, const CancellationToken& cancel);
    SkillResult equipItem(const std::string& item_id);
    SkillResult placeBlock(const Vec3i& target, const std::string& block_item, const CancellationToken& cancel);
    SkillResult buildStarterBase(const Vec3i& origin, const CancellationToken& cancel);
    SkillResult surviveCheck();
    SkillResult verifyObjective(const std::string& objective_key, const nlohmann::json& criteria);

    static std::vector<BlueprintPlacement> starterBaseBlueprint();

private:
    std::string sourceBlockForItem(const std::string& item_id) const;
    std::optional<Vec3i> findAdjacentAirForPlacement(const Vec3i& around) const;

    IMinecraftConnection& conn_;
    WorldPerception& perception_;
    const KnowledgeBase& kb_;
    AgentConfig cfg_;
};

} // namespace mcmind
