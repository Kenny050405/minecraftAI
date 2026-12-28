#include "skills/SkillEngine.hpp"
#include "skills/ActionSchema.hpp"
#include "navigation/Pathfinder3D.hpp"
#include "core/Logger.hpp"

#include <chrono>
#include <thread>

namespace mcmind {

SkillEngine::SkillEngine(IMinecraftConnection& conn,
                         WorldPerception& perception,
                         const KnowledgeBase& kb,
                         AgentConfig agent_cfg)
    : conn_(conn), perception_(perception), kb_(kb), cfg_(std::move(agent_cfg)) {}

std::string SkillEngine::sourceBlockForItem(const std::string& item_id) const {
    if (item_id == "cobblestone") return "stone";
    if (item_id == "coal") return "coal_ore";
    if (item_id == "raw_iron") return "iron_ore";
    if (item_id == "diamond") return "diamond_ore";
    return item_id;
}

std::optional<Vec3i> SkillEngine::findAdjacentAirForPlacement(const Vec3i& around) const {
    static const int kOffsets[8][2] = {{1,0},{-1,0},{0,1},{0,-1},{2,0},{-2,0},{0,2},{0,-2}};
    for (const auto& o : kOffsets) {
        Vec3i cand{around.x + o[0], around.y, around.z + o[1]};
        if (conn_.getBlockAt(cand) == "air") {
            auto below = conn_.getBlockAt({cand.x, cand.y - 1, cand.z});
            auto spec = kb_.getBlock(below);
            if (spec && spec->solid) {
                return cand;
            }
        }
    }
    return std::nullopt;
}

SkillResult SkillEngine::execute(const SkillProposal& proposal, const CancellationToken& cancel) {
    auto vr = ActionSchema::validate(proposal);
    if (!vr.valid) {
        SkillResult r{false, false, proposal.skill, vr.error, "SCHEMA_REJECTED", {}};
        perception_.recordActionOutcome(r);
        return r;
    }

    if (cancel.isCancelled()) {
        return {false, false, proposal.skill, "Cancelled before execution", "CANCELLED", {}};
    }

    SkillResult res;
    const auto& a = proposal.args;
    if (proposal.skill == "MoveTo") {
        res = moveTo({a["x"].get<int>(), a["y"].get<int>(), a["z"].get<int>()},
                     a.value("tolerance", 0), cancel);
    } else if (proposal.skill == "MineBlock") {
        res = mineBlock({a["x"].get<int>(), a["y"].get<int>(), a["z"].get<int>()}, cancel);
    } else if (proposal.skill == "CollectResource") {
        res = collectResource(a["item"].get<std::string>(), a["count"].get<int>(), cancel);
    } else if (proposal.skill == "CraftItem") {
        res = craftItem(a["item"].get<std::string>(), a["count"].get<int>(), cancel);
    } else if (proposal.skill == "SmeltItem") {
        res = smeltItem(a["item"].get<std::string>(), a["count"].get<int>(), cancel);
    } else if (proposal.skill == "EquipItem") {
        res = equipItem(a["item"].get<std::string>());
    } else if (proposal.skill == "PlaceBlock") {
        res = placeBlock({a["x"].get<int>(), a["y"].get<int>(), a["z"].get<int>()},
                         a["block"].get<std::string>(), cancel);
    } else if (proposal.skill == "BuildBlueprint") {
        res = buildStarterBase({a["origin_x"].get<int>(), a["origin_y"].get<int>(), a["origin_z"].get<int>()}, cancel);
    } else if (proposal.skill == "SurviveCheck") {
        res = surviveCheck();
    } else if (proposal.skill == "InspectInventory") {
        perception_.refresh(conn_, cfg_.max_observation_radius);
        auto ps = perception_.playerState();
        res = {true, true, "InspectInventory", "Inventory inspected", "", {{"inventory", ps.inventory}}};
    } else if (proposal.skill == "InspectBlock") {
        Vec3i pos{a["x"].get<int>(), a["y"].get<int>(), a["z"].get<int>()};
        std::string b = conn_.getBlockAt(pos);
        res = {true, true, "InspectBlock", "Block at " + pos.toString() + " is " + b, "", {{"block", b}}};
    } else if (proposal.skill == "ExploreArea") {
        perception_.refresh(conn_, cfg_.max_observation_radius);
        auto ps = perception_.playerState();
        perception_.recordWaypoint("explored_" + ps.position.toBlockPos().toString(), ps.position.toBlockPos());
        res = {true, true, "ExploreArea", "Refreshed structured world observations around " + ps.position.toBlockPos().toString(), "", {}};
    } else if (proposal.skill == "ReturnToBase") {
        auto wp = perception_.getWaypoint("starter_base");
        if (!wp) {
            res = {false, false, "ReturnToBase", "No recorded starter_base waypoint", "NO_WAYPOINT", {}};
        } else {
            res = moveTo(*wp, 2, cancel);
            res.skill = "ReturnToBase";
        }
    } else if (proposal.skill == "DepositItems") {
        Vec3i pos{a["x"].get<int>(), a["y"].get<int>(), a["z"].get<int>()};
        auto mv = moveTo(pos, 3, cancel);
        if (!mv.success) {
            res = mv;
            res.skill = "DepositItems";
        } else {
            res = conn_.depositToContainer(pos, a["item"].get<std::string>(), a["count"].get<int>());
            perception_.refresh(conn_, cfg_.max_observation_radius);
        }
    } else if (proposal.skill == "VerifyObjective") {
        res = verifyObjective(a.value("objective", ""), a);
    }

    perception_.recordActionOutcome(res);
    return res;
}

SkillResult SkillEngine::moveTo(const Vec3i& goal, int tolerance, const CancellationToken& cancel) {
    for (int attempt = 0; attempt < cfg_.max_skill_retries; ++attempt) {
        if (cancel.isCancelled()) {
            return {false, false, "MoveTo", "Cancelled during movement", "CANCELLED", {}};
        }
        perception_.refresh(conn_, cfg_.max_observation_radius);
        Vec3i start = perception_.playerState().position.toBlockPos();
        if (start == goal || (tolerance > 0 && start.euclidean(goal) <= static_cast<double>(tolerance))) {
            return {true, true, "MoveTo", "Already within target " + goal.toString(), "", {{"pos", start.toString()}}};
        }

        PathConfig pcfg;
        pcfg.safe_fall_distance = cfg_.safe_fall_distance;
        pcfg.goal_tolerance_blocks = tolerance;
        auto path = Pathfinder3D::findPath(start, goal, perception_, kb_, pcfg, cancel);
        if (!path.reachable) {
            return {false, false, "MoveTo", path.failure_reason, "UNREACHABLE", {{"nodes_expanded", path.nodes_expanded}}};
        }

        bool replan_needed = false;
        int stuck_ticks = 0;
        for (std::size_t i = 1; i < path.waypoints.size(); ++i) {
            if (cancel.isCancelled()) {
                return {false, false, "MoveTo", "Cancelled mid-path", "CANCELLED", {}};
            }
            Vec3i before = conn_.getPlayerState().position.toBlockPos();
            auto step_res = conn_.moveToStep(path.waypoints[i]);
            if (!step_res.success) {
                Logger::instance().warn("SkillEngine", "MoveTo step failed (" + step_res.message + "), replanning.");
                replan_needed = true;
                break;
            }
            Vec3i after = conn_.getPlayerState().position.toBlockPos();
            if (after == before) {
                if (++stuck_ticks >= cfg_.stuck_threshold_ticks) {
                    replan_needed = true;
                    break;
                }
            } else {
                stuck_ticks = 0;
            }
        }

        perception_.refresh(conn_, cfg_.max_observation_radius);
        Vec3i final_pos = perception_.playerState().position.toBlockPos();
        if (!replan_needed && (final_pos == goal || (tolerance > 0 && final_pos.euclidean(goal) <= static_cast<double>(tolerance)))) {
            return {true, true, "MoveTo", "Verified arrival at " + final_pos.toString(), "",
                    {{"steps", path.waypoints.size() - 1}, {"nodes_expanded", path.nodes_expanded}}};
        }
    }

    return {false, false, "MoveTo", "Failed to reach " + goal.toString() + " after replan retries", "STUCK_OR_BLOCKED", {}};
}

SkillResult SkillEngine::mineBlock(const Vec3i& target, const CancellationToken& cancel) {
    if (cancel.isCancelled()) return {false, false, "MineBlock", "Cancelled", "CANCELLED", {}};
    perception_.refresh(conn_, cfg_.max_observation_radius);

    Vec3i p = perception_.playerState().position.toBlockPos();
    if (p.euclidean(target) > 4.5) {
        auto mv = moveTo(target, 4, cancel);
        if (!mv.success) {
            return {false, false, "MineBlock", "Cannot move into mining reach of " + target.toString() + ": " + mv.message, "UNREACHABLE", {}};
        }
    }

    std::string before_block = conn_.getBlockAt(target);
    auto res = conn_.mineBlock(target);
    perception_.refresh(conn_, cfg_.max_observation_radius);
    if (!res.success) return res;

    // Post-action verification: confirm block actually became air.
    std::string after_block = conn_.getBlockAt(target);
    if (after_block != "air") {
        return {false, false, "MineBlock", "Verification failed: block at " + target.toString() + " is still " + after_block, "VERIFY_FAILED", {}};
    }
    res.verified = true;
    res.details["mined_block"] = before_block;
    return res;
}

SkillResult SkillEngine::collectResource(const std::string& item_id, int target_total_count, const CancellationToken& cancel) {
    std::string source_block = sourceBlockForItem(item_id);
    int safety_iters = 0;

    while (safety_iters++ < 80) {
        if (cancel.isCancelled()) {
            return {false, false, "CollectResource", "Cancelled while collecting " + item_id, "CANCELLED", {}};
        }
        perception_.refresh(conn_, cfg_.max_observation_radius);
        auto ps = perception_.playerState();
        int current = ps.inventory.contains(item_id) ? ps.inventory.at(item_id) : 0;
        if (current >= target_total_count) {
            return {true, true, "CollectResource",
                    "Verified inventory has " + std::to_string(current) + "x " + item_id + " (target " + std::to_string(target_total_count) + ")",
                    "", {{"item", item_id}, {"count", current}}};
        }

        auto nearest = perception_.findNearestBlock(source_block, true);
        if (!nearest) {
            return {false, false, "CollectResource",
                    "No confirmed " + source_block + " found within observation radius " + std::to_string(cfg_.max_observation_radius),
                    "RESOURCE_NOT_FOUND", {}};
        }

        auto mined = mineBlock(*nearest, cancel);
        if (!mined.success) {
            return {false, false, "CollectResource", "Failed mining " + source_block + ": " + mined.message, mined.failure_code, {}};
        }
    }

    return {false, false, "CollectResource", "Exceeded collection iteration cap for " + item_id, "TIMEOUT", {}};
}

SkillResult SkillEngine::ensureStationNearby(const std::string& station_block, const CancellationToken& cancel) {
    perception_.refresh(conn_, cfg_.max_observation_radius);
    if (auto existing = perception_.findNearestBlock(station_block, true)) {
        Vec3i p = perception_.playerState().position.toBlockPos();
        if (p.euclidean(*existing) <= 4.5) {
            return {true, true, "EnsureStation", "Station " + station_block + " already within reach", "", {}};
        }
        auto mv = moveTo(*existing, 3, cancel);
        if (mv.success) return mv;
    }

    // Place from inventory if available
    auto ps = perception_.playerState();
    if (ps.inventory.contains(station_block) && ps.inventory.at(station_block) > 0) {
        auto spot = findAdjacentAirForPlacement(ps.position.toBlockPos());
        if (spot) {
            return placeBlock(*spot, station_block, cancel);
        }
    }
    return {false, false, "EnsureStation", "No " + station_block + " placed nearby or available in inventory", "NO_STATION", {}};
}

SkillResult SkillEngine::craftItem(const std::string& item_id, int count, const CancellationToken& cancel) {
    auto recipe = kb_.getRecipe(item_id);
    if (!recipe) {
        return {false, false, "CraftItem", "Unknown recipe for " + item_id, "UNKNOWN_RECIPE", {}};
    }
    if (recipe->requires_table) {
        auto st = ensureStationNearby("crafting_table", cancel);
        if (!st.success) return {false, false, "CraftItem", st.message, "NO_CRAFTING_TABLE", {}};
    }

    int before_cnt = conn_.getPlayerState().inventory[item_id];
    auto res = conn_.craftItem(item_id, count);
    perception_.refresh(conn_, cfg_.max_observation_radius);
    if (!res.success) return res;

    int after_cnt = conn_.getPlayerState().inventory[item_id];
    if (after_cnt <= before_cnt) {
        return {false, false, "CraftItem", "Craft verification failed: inventory count did not increase", "VERIFY_FAILED", {}};
    }
    res.verified = true;
    return res;
}

SkillResult SkillEngine::smeltItem(const std::string& output_item, int count, const CancellationToken& cancel) {
    auto st = ensureStationNearby("furnace", cancel);
    if (!st.success) return {false, false, "SmeltItem", st.message, "NO_FURNACE", {}};

    int before_cnt = conn_.getPlayerState().inventory[output_item];
    auto res = conn_.smeltItem(output_item, count);
    perception_.refresh(conn_, cfg_.max_observation_radius);
    if (!res.success) return res;

    int after_cnt = conn_.getPlayerState().inventory[output_item];
    if (after_cnt < before_cnt + count) {
        return {false, false, "SmeltItem", "Smelt verification failed: expected +" + std::to_string(count) + " " + output_item, "VERIFY_FAILED", {}};
    }
    res.verified = true;
    return res;
}

SkillResult SkillEngine::equipItem(const std::string& item_id) {
    auto res = conn_.equipItem(item_id);
    perception_.refresh(conn_, cfg_.max_observation_radius);
    if (!res.success) return res;

    auto ps = conn_.getPlayerState();
    auto spec = kb_.getItem(item_id);
    bool verified = false;
    if (spec && !spec->armor_slot.empty()) {
        verified = ps.equipped_armor.contains(spec->armor_slot) &&
                   ps.equipped_armor.at(spec->armor_slot) == item_id;
    } else {
        verified = (ps.held_item == item_id);
    }
    res.verified = verified;
    res.success = verified;
    if (!verified) res.failure_code = "VERIFY_FAILED";
    return res;
}

SkillResult SkillEngine::placeBlock(const Vec3i& target, const std::string& block_item, const CancellationToken& cancel) {
    if (cancel.isCancelled()) return {false, false, "PlaceBlock", "Cancelled", "CANCELLED", {}};
    perception_.refresh(conn_, cfg_.max_observation_radius);

    // If player is standing inside target hitbox, step aside first.
    Vec3i p = perception_.playerState().position.toBlockPos();
    if (p == target || Vec3i{p.x, p.y + 1, p.z} == target) {
        static const int kSteps[4][2] = {{1,0},{-1,0},{0,1},{0,-1}};
        for (const auto& s : kSteps) {
            Vec3i side{p.x + s[0], p.y, p.z + s[1]};
            if (conn_.moveToStep(side).success) break;
        }
        perception_.refresh(conn_, cfg_.max_observation_radius);
        p = perception_.playerState().position.toBlockPos();
    }

    if (p.euclidean(target) > 4.5) {
        auto mv = moveTo(target, 4, cancel);
        if (!mv.success) {
            return {false, false, "PlaceBlock", "Cannot move within placement reach of " + target.toString(), "UNREACHABLE", {}};
        }
    }

    auto res = conn_.placeBlock(target, block_item);
    perception_.refresh(conn_, cfg_.max_observation_radius);
    if (!res.success) return res;

    std::string placed = conn_.getBlockAt(target);
    if (placed != block_item) {
        return {false, false, "PlaceBlock", "Placement verification failed at " + target.toString() + " (found " + placed + ")", "VERIFY_FAILED", {}};
    }
    res.verified = true;
    return res;
}

std::vector<BlueprintPlacement> SkillEngine::starterBaseBlueprint() {
    // Compact, practical 5x5x2 starter survival base with doorway, crafting table, furnace, chest, and torch.
    // Total oak_planks needed: 15 (layer 0 perimeter minus door) + 16 (layer 1 perimeter) = 31 oak_planks (8 oak_log -> 32 planks).
    std::vector<BlueprintPlacement> bp;
    for (int dx = 0; dx < 5; ++dx) {
        for (int dz = 0; dz < 5; ++dz) {
            bool is_edge = (dx == 0 || dx == 4 || dz == 0 || dz == 4);
            if (!is_edge) continue;
            bool is_doorway = (dx == 2 && dz == 0);
            if (!is_doorway) {
                bp.push_back({{dx, 0, dz}, "oak_planks"});
                bp.push_back({{dx, 1, dz}, "oak_planks"});
            } else {
                bp.push_back({{dx, 0, dz}, "oak_door"});
            }
        }
    }
    // Interior functional stations
    bp.push_back({{1, 0, 3}, "crafting_table"});
    bp.push_back({{2, 0, 3}, "furnace"});
    bp.push_back({{3, 0, 3}, "chest"});
    bp.push_back({{2, 1, 2}, "torch"});
    return bp;
}

SkillResult SkillEngine::buildStarterBase(const Vec3i& origin, const CancellationToken& cancel) {
    auto bp = starterBaseBlueprint();
    int placed_count = 0;
    int skipped_existing = 0;

    for (const auto& step : bp) {
        if (cancel.isCancelled()) {
            return {false, false, "BuildBlueprint", "Cancelled mid-construction", "CANCELLED", {}};
        }
        Vec3i world_pos{origin.x + step.offset.x, origin.y + step.offset.y, origin.z + step.offset.z};
        std::string cur = conn_.getBlockAt(world_pos);
        if (cur == step.block) {
            ++skipped_existing;
            continue;
        }
        if (cur != "air") {
            auto clear_res = mineBlock(world_pos, cancel);
            if (!clear_res.success) {
                return {false, false, "BuildBlueprint", "Failed clearing obstruction at " + world_pos.toString(), "CLEAR_FAILED", {}};
            }
        }
        auto pr = placeBlock(world_pos, step.block, cancel);
        if (!pr.success) {
            return {false, false, "BuildBlueprint", "Failed placing " + step.block + " at " + world_pos.toString() + ": " + pr.message, pr.failure_code, {}};
        }
        ++placed_count;
    }

    // Strict post-construction audit of every single blueprint block!
    int verified_blocks = 0;
    for (const auto& step : bp) {
        Vec3i world_pos{origin.x + step.offset.x, origin.y + step.offset.y, origin.z + step.offset.z};
        if (conn_.getBlockAt(world_pos) == step.block) {
            ++verified_blocks;
        }
    }
    if (verified_blocks != static_cast<int>(bp.size())) {
        return {false, false, "BuildBlueprint",
                "Post-build verification failed: " + std::to_string(verified_blocks) + "/" + std::to_string(bp.size()) + " blocks matched",
                "VERIFY_FAILED", {}};
    }

    perception_.recordWaypoint("starter_base", {origin.x + 2, origin.y, origin.z + 2});
    return {true, true, "BuildBlueprint",
            "Constructed and verified starter_base (" + std::to_string(verified_blocks) + "/" + std::to_string(bp.size()) +
                " blocks confirmed, " + std::to_string(placed_count) + " newly placed, " + std::to_string(skipped_existing) + " already intact)",
            "", {{"origin", origin.toString()}, {"verified_blocks", verified_blocks}}};
}

SkillResult SkillEngine::surviveCheck() {
    perception_.refresh(conn_, cfg_.max_observation_radius);
    auto ps = perception_.playerState();
    if (ps.health < cfg_.survival_min_health || ps.hunger < cfg_.survival_min_hunger) {
        for (const char* food : {"cooked_beef", "bread"}) {
            if (ps.inventory.contains(food) && ps.inventory.at(food) > 0) {
                return conn_.eatFood(food);
            }
        }
        return {false, false, "SurviveCheck", "Low health/hunger and no food available", "NO_FOOD", {}};
    }
    return {true, true, "SurviveCheck", "Vitals nominal (HP=" + std::to_string(ps.health) + ", hunger=" + std::to_string(ps.hunger) + ")", "", {}};
}

SkillResult SkillEngine::verifyObjective(const std::string& objective_key, const nlohmann::json& criteria) {
    perception_.refresh(conn_, cfg_.max_observation_radius);
    auto ps = perception_.playerState();

    if (objective_key == "full_iron_armor") {
        bool ok = ps.equipped_armor["head"] == "iron_helmet" &&
                  ps.equipped_armor["chest"] == "iron_chestplate" &&
                  ps.equipped_armor["legs"] == "iron_leggings" &&
                  ps.equipped_armor["feet"] == "iron_boots";
        return {ok, ok, "VerifyObjective",
                ok ? "Verified all 4 iron armor pieces equipped (head, chest, legs, feet)."
                   : "Incomplete iron armor equipped.",
                ok ? "" : "INCOMPLETE_ARMOR", {{"equipped_armor", ps.equipped_armor}}};
    }

    if (objective_key == "starter_base") {
        Vec3i origin{criteria.value("origin_x", -2), criteria.value("origin_y", 64), criteria.value("origin_z", 6)};
        auto bp = starterBaseBlueprint();
        int matched = 0;
        for (const auto& s : bp) {
            if (conn_.getBlockAt({origin.x + s.offset.x, origin.y + s.offset.y, origin.z + s.offset.z}) == s.block) {
                ++matched;
            }
        }
        bool ok = (matched == static_cast<int>(bp.size()));
        return {ok, ok, "VerifyObjective",
                "Starter base audit: " + std::to_string(matched) + "/" + std::to_string(bp.size()) + " blocks verified.",
                ok ? "" : "INCOMPLETE_BUILD", {{"matched", matched}, {"total", bp.size()}}};
    }

    if (criteria.contains("item") && criteria.contains("count")) {
        std::string item = criteria["item"].get<std::string>();
        int need = criteria["count"].get<int>();
        int have = ps.inventory.contains(item) ? ps.inventory.at(item) : 0;
        bool ok = have >= need;
        return {ok, ok, "VerifyObjective",
                "Inventory check for " + item + ": " + std::to_string(have) + "/" + std::to_string(need),
                ok ? "" : "INSUFFICIENT_ITEM", {{"have", have}, {"need", need}}};
    }

    return {false, false, "VerifyObjective", "Unknown objective verification rule: " + objective_key, "UNKNOWN_OBJECTIVE", {}};
}

} // namespace mcmind
