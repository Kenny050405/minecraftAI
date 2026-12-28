#include "planning/TaskPlanner.hpp"
#include "skills/SkillEngine.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <regex>

namespace mcmind {

namespace {
std::string toLowerStr(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

void addStep(ObjectivePlan& plan, const std::string& desc, const std::string& skill, const nlohmann::json& args) {
    PlanStep st;
    st.description = desc;
    st.proposal = {skill, args.is_null() ? nlohmann::json::object() : args, desc};
    plan.steps.push_back(std::move(st));
}
} // namespace

nlohmann::json ObjectivePlan::toJson() const {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& st : steps) {
        arr.push_back({
            {"description", st.description},
            {"skill", st.proposal.skill},
            {"args", st.proposal.args},
            {"reason", st.proposal.reason},
            {"completed", st.completed},
            {"verified", st.verified},
            {"attempts", st.attempts}
        });
    }
    return {
        {"objective_text", objective_text},
        {"objective_type", objective_type},
        {"current_index", current_index},
        {"finished", finished},
        {"succeeded", succeeded},
        {"summary", summary},
        {"steps", arr}
    };
}

std::optional<ObjectivePlan> ObjectivePlan::fromJson(const nlohmann::json& j) {
    if (!j.is_object() || !j.contains("objective_text") || !j.contains("steps")) return std::nullopt;
    ObjectivePlan p;
    p.objective_text = j.value("objective_text", "");
    p.objective_type = j.value("objective_type", "");
    p.current_index = j.value("current_index", std::size_t{0});
    p.finished = j.value("finished", false);
    p.succeeded = j.value("succeeded", false);
    p.summary = j.value("summary", "");
    for (const auto& s : j["steps"]) {
        PlanStep st;
        st.description = s.value("description", "");
        st.proposal.skill = s.value("skill", "");
        st.proposal.args = s.contains("args") ? s["args"] : nlohmann::json::object();
        st.proposal.reason = s.value("reason", "");
        st.completed = s.value("completed", false);
        st.verified = s.value("verified", false);
        st.attempts = s.value("attempts", 0);
        p.steps.push_back(std::move(st));
    }
    return p;
}

TaskPlanner::TaskPlanner(const KnowledgeBase& kb) : kb_(kb) {}

ObjectivePlan TaskPlanner::planFullIronArmor(const std::string& text, const PlayerState& ps) const {
    ObjectivePlan plan;
    plan.objective_text = text;
    plan.objective_type = "iron_armor";

    auto inv = ps.inventory;
    auto countOf = [&](const std::string& id) {
        return inv.contains(id) ? inv.at(id) : 0;
    };

    addStep(plan, "Check vitals before resource expedition", "SurviveCheck", {});
    addStep(plan, "Inspect current inventory & tools", "InspectInventory", {});

    bool has_stone_pick = kb_.toolTier(kb_.bestPickaxeInInventory(inv)) >= 2;
    bool has_wood_pick = kb_.toolTier(kb_.bestPickaxeInInventory(inv)) >= 1;

    // Step 1: Ensure crafting table + wooden_pickaxe + stone_pickaxe + furnace
    if (!has_stone_pick) {
        if (countOf("oak_log") < 4 && countOf("oak_planks") < 12) {
            addStep(plan, "Gather oak_log for crafting table and starter tools", "CollectResource", {{"item", "oak_log"}, {"count", 4}});
        }
        addStep(plan, "Craft oak_planks from oak_log", "CraftItem", {{"item", "oak_planks"}, {"count", 16}});
        addStep(plan, "Craft sticks for tool handles", "CraftItem", {{"item", "stick"}, {"count", 8}});
        if (countOf("crafting_table") < 1) {
            addStep(plan, "Craft crafting_table", "CraftItem", {{"item", "crafting_table"}, {"count", 1}});
        }
        if (!has_wood_pick) {
            addStep(plan, "Craft wooden_pickaxe to mine cobblestone", "CraftItem", {{"item", "wooden_pickaxe"}, {"count", 1}});
            addStep(plan, "Equip wooden_pickaxe", "EquipItem", {{"item", "wooden_pickaxe"}});
        }
        addStep(plan, "Mine 11 cobblestone (3 for stone_pickaxe + 8 for furnace)", "CollectResource", {{"item", "cobblestone"}, {"count", 11}});
        addStep(plan, "Craft stone_pickaxe to unlock iron_ore harvesting", "CraftItem", {{"item", "stone_pickaxe"}, {"count", 1}});
        addStep(plan, "Equip stone_pickaxe", "EquipItem", {{"item", "stone_pickaxe"}});
        addStep(plan, "Craft furnace for iron smelting", "CraftItem", {{"item", "furnace"}, {"count", 1}});
    } else if (countOf("furnace") < 1) {
        addStep(plan, "Collect 8 cobblestone for furnace", "CollectResource", {{"item", "cobblestone"}, {"count", 8}});
        addStep(plan, "Craft furnace", "CraftItem", {{"item", "furnace"}, {"count", 1}});
    }

    // Calculate remaining iron ingots needed for uncrafted/unequipped armor pieces
    int ingots_needed = 0;
    struct ArmorPiece { std::string id; std::string slot; int cost; };
    const ArmorPiece pieces[] = {
        {"iron_helmet", "head", 5},
        {"iron_chestplate", "chest", 8},
        {"iron_leggings", "legs", 7},
        {"iron_boots", "feet", 4}
    };
    for (const auto& ap : pieces) {
        bool already_owned = countOf(ap.id) > 0 ||
                             (ps.equipped_armor.contains(ap.slot) && ps.equipped_armor.at(ap.slot) == ap.id);
        if (!already_owned) ingots_needed += ap.cost;
    }

    int ingots_have = countOf("iron_ingot");
    int ingots_to_smelt = std::max(0, ingots_needed - ingots_have);
    if (ingots_to_smelt > 0) {
        int raw_needed = ingots_to_smelt;
        if (countOf("raw_iron") < raw_needed) {
            addStep(plan, "Mine " + std::to_string(raw_needed) + " iron_ore for raw_iron",
                    "CollectResource", {{"item", "raw_iron"}, {"count", raw_needed}});
        }
        int coal_needed = std::max(1, (ingots_to_smelt + 7) / 8);
        if (countOf("coal") < coal_needed) {
            addStep(plan, "Mine " + std::to_string(coal_needed) + " coal_ore for smelting fuel",
                    "CollectResource", {{"item", "coal"}, {"count", coal_needed}});
        }
        addStep(plan, "Smelt " + std::to_string(ingots_to_smelt) + " iron_ingot in furnace",
                "SmeltItem", {{"item", "iron_ingot"}, {"count", ingots_to_smelt}});
    }

    for (const auto& ap : pieces) {
        bool already_equipped = ps.equipped_armor.contains(ap.slot) && ps.equipped_armor.at(ap.slot) == ap.id;
        if (already_equipped) continue;
        if (countOf(ap.id) <= 0) {
            addStep(plan, "Craft " + ap.id, "CraftItem", {{"item", ap.id}, {"count", 1}});
        }
        addStep(plan, "Equip " + ap.id, "EquipItem", {{"item", ap.id}});
    }

    addStep(plan, "Verify complete iron armor set equipped", "VerifyObjective", {{"objective", "full_iron_armor"}});
    return plan;
}

ObjectivePlan TaskPlanner::planStarterBase(const std::string& text, const WorldPerception& perception) const {
    ObjectivePlan plan;
    plan.objective_text = text;
    plan.objective_type = "starter_base";

    const Vec3i base_origin{-2, 64, 6};
    PlayerState ps = perception.playerState();
    auto inv = ps.inventory;
    auto countOf = [&](const std::string& id) {
        return inv.contains(id) ? inv.at(id) : 0;
    };

    // Inspect confirmed world blocks against blueprint so restart recovery only gathers missing deficits.
    std::map<std::string, int> missing;
    for (const auto& step : SkillEngine::starterBaseBlueprint()) {
        Vec3i wp{base_origin.x + step.offset.x, base_origin.y + step.offset.y, base_origin.z + step.offset.z};
        auto ob = perception.getBlockObservation(wp);
        bool intact = (ob.confidence == ObservationConfidence::CONFIRMED || ob.confidence == ObservationConfidence::RECENT) &&
                      ob.block_id == step.block;
        if (!intact) {
            missing[step.block] += 1;
        }
    }

    int need_planks_wall = std::max(0, missing["oak_planks"] - countOf("oak_planks"));
    int need_door = std::max(0, missing["oak_door"] - countOf("oak_door"));
    int need_chest = std::max(0, missing["chest"] - countOf("chest"));
    int need_furnace = std::max(0, missing["furnace"] - countOf("furnace"));
    int need_torch = std::max(0, missing["torch"] - countOf("torch"));
    int need_interior_table = std::max(0, missing["crafting_table"] - countOf("crafting_table"));

    bool need_pickaxe = (need_furnace > 0 || (need_torch > 0 && countOf("coal") < 1)) &&
                        kb_.toolTier(kb_.bestPickaxeInInventory(inv)) < 1;
    bool need_table_for_crafting = (need_door > 0 || need_chest > 0 || need_furnace > 0 || need_pickaxe);
    bool has_placed_table = perception.findNearestBlock("crafting_table", true).has_value();

    int total_tables_to_craft = need_interior_table;
    if (need_table_for_crafting && !has_placed_table && countOf("crafting_table") <= need_interior_table) {
        total_tables_to_craft += 1; // 1 working table + interior base table
    }

    int sticks_needed = (need_pickaxe ? 2 : 0) + (need_torch > 0 ? 1 : 0);
    int sticks_deficit = std::max(0, sticks_needed - countOf("stick"));
    int stick_batches = (sticks_deficit + 3) / 4;

    int planks_for_crafts = total_tables_to_craft * 4 +
                            stick_batches * 2 +
                            (need_pickaxe ? 3 : 0) +
                            need_chest * 8 +
                            (need_door > 0 ? 6 : 0);
    int total_planks_needed = missing["oak_planks"] + planks_for_crafts;
    int planks_deficit = std::max(0, total_planks_needed - countOf("oak_planks"));
    int logs_needed = (planks_deficit + 3) / 4;

    addStep(plan, "Check survival vitals", "SurviveCheck", {});
    addStep(plan, "Survey surroundings before gathering materials", "ExploreArea", {});

    if (logs_needed > 0) {
        if (countOf("oak_log") < logs_needed) {
            addStep(plan, "Gather " + std::to_string(logs_needed) + " oak_log for shelter walls, stations, and tools",
                    "CollectResource", {{"item", "oak_log"}, {"count", logs_needed}});
        }
        addStep(plan, "Craft oak_planks for shelter construction", "CraftItem", {{"item", "oak_planks"}, {"count", logs_needed * 4}});
    }
    if (stick_batches > 0) {
        addStep(plan, "Craft sticks for tools and torches", "CraftItem", {{"item", "stick"}, {"count", stick_batches * 4}});
    }
    if (total_tables_to_craft > 0) {
        addStep(plan, "Craft " + std::to_string(total_tables_to_craft) + " crafting_table",
                "CraftItem", {{"item", "crafting_table"}, {"count", total_tables_to_craft}});
    }
    if (need_pickaxe) {
        addStep(plan, "Craft wooden_pickaxe for stone and coal", "CraftItem", {{"item", "wooden_pickaxe"}, {"count", 1}});
        addStep(plan, "Equip wooden_pickaxe", "EquipItem", {{"item", "wooden_pickaxe"}});
    }
    if (need_furnace > 0) {
        int cobble_need = need_furnace * 8;
        if (countOf("cobblestone") < cobble_need) {
            addStep(plan, "Mine " + std::to_string(cobble_need) + " cobblestone for base furnace",
                    "CollectResource", {{"item", "cobblestone"}, {"count", cobble_need}});
        }
        addStep(plan, "Craft furnace", "CraftItem", {{"item", "furnace"}, {"count", need_furnace}});
    }
    if (need_torch > 0) {
        if (countOf("coal") < 1) {
            addStep(plan, "Mine coal_ore for interior base lighting", "CollectResource", {{"item", "coal"}, {"count", 1}});
        }
        addStep(plan, "Craft torches for lighting", "CraftItem", {{"item", "torch"}, {"count", 4}});
    }
    if (need_chest > 0) {
        addStep(plan, "Craft storage chest", "CraftItem", {{"item", "chest"}, {"count", need_chest}});
    }
    if (need_door > 0) {
        addStep(plan, "Craft oak_door", "CraftItem", {{"item", "oak_door"}, {"count", 1}});
    }

    (void)need_planks_wall;
    addStep(plan, "Build 5x5 starter survival base at " + base_origin.toString(),
            "BuildBlueprint", {{"blueprint", "starter_base"}, {"origin_x", base_origin.x}, {"origin_y", base_origin.y}, {"origin_z", base_origin.z}});
    addStep(plan, "Verify every block of starter base",
            "VerifyObjective", {{"objective", "starter_base"}, {"origin_x", base_origin.x}, {"origin_y", base_origin.y}, {"origin_z", base_origin.z}});
    return plan;
}

ObjectivePlan TaskPlanner::planGatherResource(const std::string& text, const std::string& item, int count, const PlayerState& ps) const {
    ObjectivePlan plan;
    plan.objective_text = text;
    plan.objective_type = "gather_resource";

    auto deps = kb_.resolveDependencies(item, count, ps.inventory);
    addStep(plan, "Check vitals", "SurviveCheck", {});
    for (const auto& d : deps) {
        if (d.action == "gather") {
            addStep(plan, "Collect " + std::to_string(d.count) + "x " + d.item_id,
                    "CollectResource", {{"item", d.item_id}, {"count", d.count}});
        } else if (d.action == "craft") {
            addStep(plan, "Craft " + std::to_string(d.count) + "x " + d.item_id,
                    "CraftItem", {{"item", d.item_id}, {"count", d.count}});
        } else if (d.action == "smelt") {
            addStep(plan, "Smelt " + std::to_string(d.count) + "x " + d.item_id,
                    "SmeltItem", {{"item", d.item_id}, {"count", d.count}});
        }
    }
    addStep(plan, "Verify collected " + std::to_string(count) + "x " + item,
            "VerifyObjective", {{"item", item}, {"count", count}});
    return plan;
}

ObjectivePlan TaskPlanner::buildPlan(const std::string& objective_text, const WorldPerception& perception) const {
    std::string lower = toLowerStr(objective_text);
    PlayerState ps = perception.playerState();

    if (lower.find("iron armor") != std::string::npos || lower.find("iron_armor") != std::string::npos) {
        return planFullIronArmor(objective_text, ps);
    }
    if (lower.find("starter base") != std::string::npos || lower.find("build a base") != std::string::npos ||
        lower.find("shelter") != std::string::npos || lower.find("house") != std::string::npos) {
        return planStarterBase(objective_text, perception);
    }
    if (lower.find("return to base") != std::string::npos || lower.find("go back to base") != std::string::npos) {
        ObjectivePlan p;
        p.objective_text = objective_text;
        p.objective_type = "return_base";
        addStep(p, "Navigate back to recorded starter_base waypoint", "ReturnToBase", {});
        return p;
    }

    // Try extracting numeric count + resource item
    int count = 4;
    std::smatch m;
    if (std::regex_search(lower, m, std::regex(R"(\b([1-9][0-9]?)\b)"))) {
        count = std::stoi(m[1].str());
    }
    if (lower.find("wood") != std::string::npos || lower.find("oak_log") != std::string::npos || lower.find("log") != std::string::npos) {
        return planGatherResource(objective_text, "oak_log", count, ps);
    }
    if (lower.find("cobblestone") != std::string::npos || lower.find("stone") != std::string::npos) {
        return planGatherResource(objective_text, "cobblestone", count, ps);
    }
    if (lower.find("coal") != std::string::npos) {
        return planGatherResource(objective_text, "coal", count, ps);
    }
    if (lower.find("iron") != std::string::npos) {
        return planGatherResource(objective_text, "iron_ingot", count, ps);
    }

    // Default safe reconnaissance plan
    ObjectivePlan p;
    p.objective_text = objective_text;
    p.objective_type = "explore";
    addStep(p, "Check survival vitals", "SurviveCheck", {});
    addStep(p, "Inspect surroundings and record local observations", "ExploreArea", {});
    addStep(p, "Inspect inventory", "InspectInventory", {});
    return p;
}

bool TaskPlanner::saveCheckpoint(const ObjectivePlan& plan, const std::string& path) {
    namespace fs = std::filesystem;
    fs::path p(path);
    if (p.has_parent_path()) {
        std::error_code ec;
        fs::create_directories(p.parent_path(), ec);
    }
    std::ofstream ofs(path);
    if (!ofs.is_open()) return false;
    ofs << plan.toJson().dump(2);
    return ofs.good();
}

std::optional<ObjectivePlan> TaskPlanner::loadCheckpoint(const std::string& path) {
    std::ifstream ifs(path);
    if (!ifs.is_open()) return std::nullopt;
    try {
        nlohmann::json j;
        ifs >> j;
        return ObjectivePlan::fromJson(j);
    } catch (...) {
        return std::nullopt;
    }
}

} // namespace mcmind
