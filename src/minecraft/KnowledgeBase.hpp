#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace mcmind {

struct BlockSpec {
    std::string id;
    bool solid = true;
    bool hazard = false;
    bool liquid = false;
    double hardness = 1.0;
    std::string min_tool = "none";
    std::string preferred_tool = "none";
    std::string drop = "none";
    int drop_count = 0;
};

struct ItemSpec {
    std::string id;
    int stack_size = 64;
    std::string category;
    int durability = -1;
    int tier = 0;
    std::string armor_slot;
    int armor_points = 0;
    int hunger_restore = 0;
    int smelt_items = 0;
};

struct RecipeSpec {
    std::string output_id;
    int output_count = 1;
    bool requires_table = false;
    std::map<std::string, int> ingredients;
};

struct SmeltingSpec {
    std::string output_id;
    std::string input_id;
    int output_count = 1;
    int fuel_cost = 1;
};

struct VillagerProfessionSpec {
    std::string profession;
    std::string workstation;
    std::vector<std::string> notable_trades;
};

struct DependencyStep {
    std::string action; // "gather", "craft", "smelt"
    std::string item_id;
    int count = 0;
    bool requires_table = false;
};

class KnowledgeBase {
public:
    bool loadFromFile(const std::string& json_path);

    const std::string& version() const { return version_; }
    std::optional<BlockSpec> getBlock(const std::string& id) const;
    std::optional<ItemSpec> getItem(const std::string& id) const;
    std::optional<RecipeSpec> getRecipe(const std::string& output_id) const;
    std::optional<SmeltingSpec> getSmelting(const std::string& output_id) const;
    std::optional<VillagerProfessionSpec> getVillagerProfession(const std::string& prof) const;
    std::optional<std::string> getMechanicNote(const std::string& topic) const;

    int toolTier(const std::string& tool_id) const;
    bool canMineBlock(const std::string& block_id, const std::string& best_pickaxe_id) const;
    std::string bestPickaxeInInventory(const std::map<std::string, int>& inventory) const;

    // Resolves missing resources & intermediate crafting/smelting steps in topological order.
    std::vector<DependencyStep> resolveDependencies(const std::string& target_item,
                                                    int target_count,
                                                    const std::map<std::string, int>& current_inventory) const;

    // Searches mechanics, recipes, blocks, and villager data for text-based RAG context.
    std::string queryContext(const std::string& question) const;

private:
    std::string version_ = "unknown";
    std::map<std::string, BlockSpec> blocks_;
    std::map<std::string, ItemSpec> items_;
    std::map<std::string, RecipeSpec> recipes_;
    std::map<std::string, SmeltingSpec> smelting_;
    std::map<std::string, int> tool_tiers_;
    std::map<std::string, VillagerProfessionSpec> villagers_;
    std::map<std::string, std::string> mechanics_notes_;
};

} // namespace mcmind
