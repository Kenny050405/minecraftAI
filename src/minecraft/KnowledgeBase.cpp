#include "minecraft/KnowledgeBase.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <sstream>
#include <nlohmann/json.hpp>

namespace mcmind {

namespace {
std::string toLowerCopy(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}
} // namespace

bool KnowledgeBase::loadFromFile(const std::string& json_path) {
    std::ifstream ifs(json_path);
    if (!ifs.is_open()) return false;

    nlohmann::json j;
    ifs >> j;

    version_ = j.value("minecraft_version", "unknown");
    blocks_.clear();
    items_.clear();
    recipes_.clear();
    smelting_.clear();
    tool_tiers_.clear();
    villagers_.clear();
    mechanics_notes_.clear();

    if (j.contains("tool_tiers")) {
        for (auto& [k, v] : j["tool_tiers"].items()) {
            tool_tiers_[k] = v.get<int>();
        }
    }
    if (j.contains("blocks")) {
        for (auto& [k, v] : j["blocks"].items()) {
            BlockSpec b;
            b.id = k;
            b.solid = v.value("solid", true);
            b.hazard = v.value("hazard", false);
            b.liquid = v.value("liquid", false);
            b.hardness = v.value("hardness", 1.0);
            b.min_tool = v.value("min_tool", "none");
            b.preferred_tool = v.value("preferred_tool", "none");
            b.drop = v.value("drop", "none");
            b.drop_count = v.value("drop_count", 0);
            blocks_[k] = b;
        }
    }
    if (j.contains("items")) {
        for (auto& [k, v] : j["items"].items()) {
            ItemSpec it;
            it.id = k;
            it.stack_size = v.value("stack_size", 64);
            it.category = v.value("category", "misc");
            it.durability = v.value("durability", -1);
            it.tier = v.value("tier", 0);
            it.armor_slot = v.value("slot", "");
            it.armor_points = v.value("armor_points", 0);
            it.hunger_restore = v.value("hunger_restore", 0);
            it.smelt_items = v.value("smelt_items", 0);
            items_[k] = it;
        }
    }
    if (j.contains("recipes")) {
        for (auto& [k, v] : j["recipes"].items()) {
            RecipeSpec r;
            r.output_id = k;
            r.output_count = v.value("output_count", 1);
            r.requires_table = v.value("requires_table", false);
            if (v.contains("ingredients")) {
                for (auto& [ing, cnt] : v["ingredients"].items()) {
                    r.ingredients[ing] = cnt.get<int>();
                }
            }
            recipes_[k] = r;
        }
    }
    if (j.contains("smelting")) {
        for (auto& [k, v] : j["smelting"].items()) {
            SmeltingSpec s;
            s.output_id = k;
            s.input_id = v.value("input", "");
            s.output_count = v.value("output_count", 1);
            s.fuel_cost = v.value("fuel_cost", 1);
            smelting_[k] = s;
        }
    }
    if (j.contains("villager_professions")) {
        for (auto& [k, v] : j["villager_professions"].items()) {
            VillagerProfessionSpec vp;
            vp.profession = k;
            vp.workstation = v.value("workstation", "");
            if (v.contains("notable_trades")) {
                for (const auto& t : v["notable_trades"]) {
                    vp.notable_trades.push_back(t.get<std::string>());
                }
            }
            villagers_[k] = vp;
        }
    }
    if (j.contains("mechanics_notes")) {
        for (auto& [k, v] : j["mechanics_notes"].items()) {
            mechanics_notes_[k] = v.get<std::string>();
        }
    }
    return true;
}

std::optional<BlockSpec> KnowledgeBase::getBlock(const std::string& id) const {
    auto it = blocks_.find(id);
    if (it == blocks_.end()) return std::nullopt;
    return it->second;
}

std::optional<ItemSpec> KnowledgeBase::getItem(const std::string& id) const {
    auto it = items_.find(id);
    if (it == items_.end()) return std::nullopt;
    return it->second;
}

std::optional<RecipeSpec> KnowledgeBase::getRecipe(const std::string& output_id) const {
    auto it = recipes_.find(output_id);
    if (it == recipes_.end()) return std::nullopt;
    return it->second;
}

std::optional<SmeltingSpec> KnowledgeBase::getSmelting(const std::string& output_id) const {
    auto it = smelting_.find(output_id);
    if (it == smelting_.end()) return std::nullopt;
    return it->second;
}

std::optional<VillagerProfessionSpec> KnowledgeBase::getVillagerProfession(const std::string& prof) const {
    auto it = villagers_.find(prof);
    if (it == villagers_.end()) return std::nullopt;
    return it->second;
}

std::optional<std::string> KnowledgeBase::getMechanicNote(const std::string& topic) const {
    auto it = mechanics_notes_.find(topic);
    if (it == mechanics_notes_.end()) return std::nullopt;
    return it->second;
}

int KnowledgeBase::toolTier(const std::string& tool_id) const {
    auto it = tool_tiers_.find(tool_id);
    return it == tool_tiers_.end() ? 0 : it->second;
}

bool KnowledgeBase::canMineBlock(const std::string& block_id, const std::string& best_pickaxe_id) const {
    auto b = getBlock(block_id);
    if (!b) return false;
    if (b->hardness < 0.0) return false; // unbreakable
    return toolTier(best_pickaxe_id) >= toolTier(b->min_tool);
}

std::string KnowledgeBase::bestPickaxeInInventory(const std::map<std::string, int>& inventory) const {
    std::string best = "none";
    int best_tier = 0;
    for (const auto& [item, count] : inventory) {
        if (count <= 0) continue;
        int t = toolTier(item);
        if (t > best_tier) {
            best_tier = t;
            best = item;
        }
    }
    return best;
}

std::vector<DependencyStep> KnowledgeBase::resolveDependencies(
    const std::string& target_item,
    int target_count,
    const std::map<std::string, int>& current_inventory) const {

    std::map<std::string, int> virtual_inv = current_inventory;
    std::vector<DependencyStep> steps;

    std::function<void(const std::string&, int, int)> resolve =
        [&](const std::string& item, int need, int depth) {
            if (need <= 0 || depth > 12) return;

            int have = virtual_inv[item];
            if (have >= need) {
                virtual_inv[item] -= need;
                return;
            }
            int deficit = need - have;
            virtual_inv[item] = 0;

            if (auto r = getRecipe(item)) {
                int batches = (deficit + r->output_count - 1) / r->output_count;
                for (const auto& [ing, ing_cnt] : r->ingredients) {
                    resolve(ing, ing_cnt * batches, depth + 1);
                }
                int produced = batches * r->output_count;
                if (produced > deficit) {
                    virtual_inv[item] += (produced - deficit);
                }
                steps.push_back({"craft", item, produced, r->requires_table});
                return;
            }
            if (auto s = getSmelting(item)) {
                int batches = (deficit + s->output_count - 1) / s->output_count;
                resolve(s->input_id, batches, depth + 1);
                int coal_needed = std::max(1, (batches + 7) / 8);
                resolve("coal", coal_needed, depth + 1);
                steps.push_back({"smelt", item, batches * s->output_count, false});
                return;
            }
            steps.push_back({"gather", item, deficit, false});
        };

    resolve(target_item, target_count, 0);
    return steps;
}

std::string KnowledgeBase::queryContext(const std::string& question) const {
    std::string q = toLowerCopy(question);
    std::ostringstream oss;
    oss << "[Minecraft " << version_ << " Verified Data]\n";
    bool matched = false;

    for (const auto& [topic, note] : mechanics_notes_) {
        if (q.find(toLowerCopy(topic)) != std::string::npos ||
            (topic == "villagers" && q.find("villager") != std::string::npos) ||
            (topic == "enchantments" && q.find("enchant") != std::string::npos) ||
            (topic == "iron_distribution_1_21" && q.find("iron") != std::string::npos)) {
            oss << "- " << topic << ": " << note << "\n";
            matched = true;
        }
    }

    if (q.find("villager") != std::string::npos || q.find("trade") != std::string::npos) {
        oss << "- Villager workstations: ";
        bool first = true;
        for (const auto& [prof, vp] : villagers_) {
            if (!first) oss << ", ";
            oss << prof << " (" << vp.workstation << ")";
            first = false;
        }
        oss << "\n";
        matched = true;
    }

    for (const auto& [id, r] : recipes_) {
        std::string spaced = id;
        std::replace(spaced.begin(), spaced.end(), '_', ' ');
        if (q.find(id) != std::string::npos || q.find(spaced) != std::string::npos) {
            oss << "- Recipe " << id << " (x" << r.output_count
                << (r.requires_table ? ", crafting_table" : ", 2x2 inventory") << "): ";
            bool first = true;
            for (const auto& [ing, cnt] : r.ingredients) {
                if (!first) oss << " + ";
                oss << cnt << "x " << ing;
                first = false;
            }
            oss << "\n";
            matched = true;
        }
    }

    for (const auto& [id, b] : blocks_) {
        std::string spaced = id;
        std::replace(spaced.begin(), spaced.end(), '_', ' ');
        if (q.find(id) != std::string::npos || q.find(spaced) != std::string::npos) {
            oss << "- Block " << id << ": hardness=" << b.hardness
                << ", min_tool=" << b.min_tool << ", drop=" << b.drop << "\n";
            matched = true;
        }
    }

    if (!matched) {
        return "";
    }
    return oss.str();
}

} // namespace mcmind
