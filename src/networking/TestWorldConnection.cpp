#include "networking/TestWorldConnection.hpp"

#include <algorithm>
#include <cmath>

namespace mcmind {

TestWorldConnection::TestWorldConnection(const KnowledgeBase& kb, std::string version)
    : kb_(kb), version_(std::move(version)) {
    generateDefaultSurvivalWorld();
}

void TestWorldConnection::generateDefaultSurvivalWorld() {
    std::lock_guard<std::mutex> lock(mutex_);
    world_blocks_.clear();
    chests_.clear();
    entities_.clear();

    // Flat survival plateau from [-20..20] x [-20..20]
    // y=60..61: stone, y=62: dirt, y=63: grass_block, y>=64: air
    for (int x = -20; x <= 20; ++x) {
        for (int z = -20; z <= 20; ++z) {
            world_blocks_[{x, 59, z}] = "bedrock";
            world_blocks_[{x, 60, z}] = "stone";
            world_blocks_[{x, 61, z}] = "stone";
            world_blocks_[{x, 62, z}] = "dirt";
            world_blocks_[{x, 63, z}] = "grass_block";
        }
    }

    // Oak trees around (3..5, 64..67, 2) and (-4, 64..67, 4)
    for (int y = 64; y <= 67; ++y) {
        world_blocks_[{3, y, 2}] = "oak_log";
        world_blocks_[{5, y, -2}] = "oak_log";
        world_blocks_[{-4, y, 4}] = "oak_log";
        world_blocks_[{-6, y, -3}] = "oak_log";
        world_blocks_[{8, y, 5}] = "oak_log";
    }

    // Exposed quarry / rocky outcrop with stone, coal_ore, and iron_ore veins
    // Accessible directly from surface without digging blind shafts.
    for (int x = -8; x <= -2; ++x) {
        world_blocks_[{x, 64, -5}] = "stone";
        world_blocks_[{x, 64, -6}] = "stone";
    }
    // Coal ore vein (8 blocks)
    for (int x = -7; x <= -4; ++x) {
        world_blocks_[{x, 64, -7}] = "coal_ore";
        world_blocks_[{x, 65, -7}] = "coal_ore";
    }
    // Iron ore deposit (30 blocks, plenty for full 24-ingot armor + tools)
    for (int x = 4; x <= 13; ++x) {
        for (int y = 64; y <= 66; ++y) {
            world_blocks_[{x, y, -6}] = "iron_ore";
        }
    }

    // Lava pool hazard between (6,63,0) and (8,63,2) to test hazard-avoiding 3D pathfinding
    for (int x = 6; x <= 8; ++x) {
        for (int z = 0; z <= 2; ++z) {
            world_blocks_[{x, 63, z}] = "lava";
        }
    }

    // Small water creek at x=10, z=-1..3
    for (int z = -1; z <= 3; ++z) {
        world_blocks_[{10, 63, z}] = "water";
    }

    // Elevated step-up ledge at (12, 64, 0..3) and (13, 65, 0..3)
    for (int z = 0; z <= 3; ++z) {
        world_blocks_[{12, 64, z}] = "stone";
        world_blocks_[{13, 64, z}] = "stone";
        world_blocks_[{13, 65, z}] = "grass_block";
    }

    // Reset player at (0, 64, 0) with starter bread only
    player_ = PlayerState{};
    player_.position = {0.5, 64.0, 0.5};
    player_.health = 20.0;
    player_.hunger = 20;
    player_.inventory["bread"] = 3;

    // Peaceful villager at a nearby outpost (-14, 64, 12)
    entities_.push_back({"villager_1", "villager", {-14.5, 64.0, 12.5}, 20.0, false});
}

bool TestWorldConnection::connect() {
    std::lock_guard<std::mutex> lock(mutex_);
    connected_ = true;
    return true;
}

void TestWorldConnection::disconnect() {
    std::lock_guard<std::mutex> lock(mutex_);
    connected_ = false;
}

bool TestWorldConnection::isConnected() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return connected_;
}

std::string TestWorldConnection::getBlockUnlocked(const Vec3i& pos) const {
    auto it = world_blocks_.find(pos);
    if (it != world_blocks_.end()) return it->second;
    if (pos.y <= 59) return "bedrock";
    if (pos.y <= 61) return "stone";
    if (pos.y == 62) return "dirt";
    if (pos.y == 63) return "grass_block";
    return "air";
}

bool TestWorldConnection::hasNearbyBlockUnlocked(const std::string& block_id, int radius) const {
    Vec3i p = player_.position.toBlockPos();
    for (int dx = -radius; dx <= radius; ++dx) {
        for (int dy = -radius; dy <= radius; ++dy) {
            for (int dz = -radius; dz <= radius; ++dz) {
                if (getBlockUnlocked({p.x + dx, p.y + dy, p.z + dz}) == block_id) {
                    return true;
                }
            }
        }
    }
    return false;
}

PlayerState TestWorldConnection::getPlayerState() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return player_;
}

std::vector<ObservedBlock> TestWorldConnection::getBlocksInRadius(int radius) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<ObservedBlock> out;
    Vec3i c = player_.position.toBlockPos();
    int64_t ts = nowEpochMs();
    int r = std::clamp(radius, 1, 20);
    for (int x = c.x - r; x <= c.x + r; ++x) {
        for (int y = std::max(59, c.y - 4); y <= c.y + 5; ++y) {
            for (int z = c.z - r; z <= c.z + r; ++z) {
                Vec3i pos{x, y, z};
                std::string id = getBlockUnlocked(pos);
                out.push_back({pos, id, ObservationConfidence::CONFIRMED, ts});
            }
        }
    }
    return out;
}

std::vector<EntityInfo> TestWorldConnection::getNearbyEntities(int radius) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<EntityInfo> out;
    Vec3i p = player_.position.toBlockPos();
    for (const auto& e : entities_) {
        if (e.position.toBlockPos().euclidean(p) <= static_cast<double>(radius)) {
            out.push_back(e);
        }
    }
    return out;
}

std::string TestWorldConnection::getBlockAt(const Vec3i& pos) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return getBlockUnlocked(pos);
}

SkillResult TestWorldConnection::moveToStep(const Vec3i& next_pos) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!connected_) return {false, false, "MoveTo", "Not connected", "DISCONNECTED", {}};

    Vec3i cur = player_.position.toBlockPos();
    int horiz_dist = std::abs(next_pos.x - cur.x) + std::abs(next_pos.z - cur.z);
    int dy = next_pos.y - cur.y;
    if (horiz_dist > 2 || dy > 1 || dy < -4) {
        return {false, false, "MoveTo", "Invalid single-step delta from " + cur.toString() + " to " + next_pos.toString(), "INVALID_STEP", {}};
    }

    auto feet_spec = kb_.getBlock(getBlockUnlocked(next_pos));
    auto head_spec = kb_.getBlock(getBlockUnlocked({next_pos.x, next_pos.y + 1, next_pos.z}));
    auto below_spec = kb_.getBlock(getBlockUnlocked({next_pos.x, next_pos.y - 1, next_pos.z}));

    if ((feet_spec && feet_spec->solid) || (head_spec && head_spec->solid)) {
        return {false, false, "MoveTo", "Collision: target cell blocked at " + next_pos.toString(), "BLOCKED", {}};
    }
    if ((feet_spec && feet_spec->hazard) || (below_spec && below_spec->hazard)) {
        player_.health = std::max(0.0, player_.health - 4.0);
        return {false, false, "MoveTo", "Hazard collision (lava) prevented step at " + next_pos.toString(), "HAZARD", {}};
    }

    bool standing_in_water = feet_spec && feet_spec->liquid;
    bool solid_support = below_spec && (below_spec->solid || below_spec->liquid);
    if (!standing_in_water && !solid_support) {
        return {false, false, "MoveTo", "No walkable support beneath " + next_pos.toString(), "NO_SUPPORT", {}};
    }

    if (dy < -3) {
        player_.health = std::max(0.0, player_.health - static_cast<double>((-dy) - 3));
    }

    player_.position = {next_pos.x + 0.5, static_cast<double>(next_pos.y), next_pos.z + 0.5};
    player_.in_water = standing_in_water;
    player_.on_ground = !standing_in_water;
    return {true, true, "MoveTo", "Moved to " + next_pos.toString(), "", {{"x", next_pos.x}, {"y", next_pos.y}, {"z", next_pos.z}}};
}

SkillResult TestWorldConnection::mineBlock(const Vec3i& pos) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!connected_) return {false, false, "MineBlock", "Not connected", "DISCONNECTED", {}};

    Vec3i p = player_.position.toBlockPos();
    if (p.euclidean(pos) > 5.0) {
        return {false, false, "MineBlock", "Block out of reach (dist > 5.0)", "OUT_OF_REACH", {}};
    }
    std::string id = getBlockUnlocked(pos);
    if (id == "air") {
        return {false, false, "MineBlock", "No block at " + pos.toString(), "EMPTY_TARGET", {}};
    }
    auto spec = kb_.getBlock(id);
    if (!spec || spec->hardness < 0.0 || spec->liquid) {
        return {false, false, "MineBlock", "Block cannot be mined: " + id, "UNMINEABLE", {}};
    }
    std::string best_tool = kb_.bestPickaxeInInventory(player_.inventory);
    if (!kb_.canMineBlock(id, best_tool)) {
        return {false, false, "MineBlock",
                "Insufficient tool tier to harvest " + id + " (requires " + spec->min_tool + ", have " + best_tool + ")",
                "TOOL_TIER_TOO_LOW", {}};
    }

    world_blocks_[pos] = "air";
    if (spec->drop != "none" && spec->drop_count > 0) {
        player_.inventory[spec->drop] += spec->drop_count;
    }
    return {true, true, "MineBlock", "Mined " + id + " at " + pos.toString() + " -> +" + std::to_string(spec->drop_count) + " " + spec->drop, "", {{"drop", spec->drop}, {"count", spec->drop_count}}};
}

SkillResult TestWorldConnection::placeBlock(const Vec3i& pos, const std::string& block_item) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!connected_) return {false, false, "PlaceBlock", "Not connected", "DISCONNECTED", {}};

    if (player_.inventory[block_item] <= 0) {
        return {false, false, "PlaceBlock", "Missing item in inventory: " + block_item, "MISSING_ITEM", {}};
    }
    Vec3i p = player_.position.toBlockPos();
    if (p.euclidean(pos) > 5.0) {
        return {false, false, "PlaceBlock", "Placement target out of reach", "OUT_OF_REACH", {}};
    }
    if (pos == p || pos == Vec3i{p.x, p.y + 1, p.z}) {
        return {false, false, "PlaceBlock", "Cannot place block inside player hitbox", "HITBOX_COLLISION", {}};
    }
    std::string cur = getBlockUnlocked(pos);
    if (cur != "air" && cur != "water") {
        return {false, false, "PlaceBlock", "Target position already occupied by " + cur, "OCCUPIED", {}};
    }

    player_.inventory[block_item] -= 1;
    if (player_.inventory[block_item] == 0) player_.inventory.erase(block_item);
    world_blocks_[pos] = block_item;
    return {true, true, "PlaceBlock", "Placed " + block_item + " at " + pos.toString(), "", {{"block", block_item}}};
}

SkillResult TestWorldConnection::craftItem(const std::string& item_id, int count) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!connected_) return {false, false, "CraftItem", "Not connected", "DISCONNECTED", {}};

    auto recipe = kb_.getRecipe(item_id);
    if (!recipe) {
        return {false, false, "CraftItem", "Unknown recipe for " + item_id, "UNKNOWN_RECIPE", {}};
    }
    if (recipe->requires_table && !hasNearbyBlockUnlocked("crafting_table", 5)) {
        return {false, false, "CraftItem", "Crafting " + item_id + " requires a placed crafting_table within 5 blocks", "NO_CRAFTING_TABLE", {}};
    }

    int batches = (count + recipe->output_count - 1) / recipe->output_count;
    for (const auto& [ing, ing_cnt] : recipe->ingredients) {
        int needed = ing_cnt * batches;
        if (player_.inventory[ing] < needed) {
            return {false, false, "CraftItem",
                    "Insufficient " + ing + " (need " + std::to_string(needed) + ", have " + std::to_string(player_.inventory[ing]) + ")",
                    "MISSING_INGREDIENT", {}};
        }
    }
    for (const auto& [ing, ing_cnt] : recipe->ingredients) {
        int needed = ing_cnt * batches;
        player_.inventory[ing] -= needed;
        if (player_.inventory[ing] == 0) player_.inventory.erase(ing);
    }
    int produced = batches * recipe->output_count;
    player_.inventory[item_id] += produced;
    return {true, true, "CraftItem", "Crafted " + std::to_string(produced) + "x " + item_id, "", {{"item", item_id}, {"count", produced}}};
}

SkillResult TestWorldConnection::smeltItem(const std::string& output_item, int count) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!connected_) return {false, false, "SmeltItem", "Not connected", "DISCONNECTED", {}};

    auto spec = kb_.getSmelting(output_item);
    if (!spec) {
        return {false, false, "SmeltItem", "No smelting recipe for " + output_item, "UNKNOWN_SMELT", {}};
    }
    if (!hasNearbyBlockUnlocked("furnace", 5)) {
        return {false, false, "SmeltItem", "Smelting requires a placed furnace within 5 blocks", "NO_FURNACE", {}};
    }
    if (player_.inventory[spec->input_id] < count) {
        return {false, false, "SmeltItem", "Insufficient input " + spec->input_id, "MISSING_INPUT", {}};
    }
    int coal_needed = std::max(1, (count + 7) / 8);
    if (player_.inventory["coal"] < coal_needed) {
        return {false, false, "SmeltItem", "Insufficient coal fuel (need " + std::to_string(coal_needed) + ")", "MISSING_FUEL", {}};
    }

    player_.inventory[spec->input_id] -= count;
    if (player_.inventory[spec->input_id] == 0) player_.inventory.erase(spec->input_id);
    player_.inventory["coal"] -= coal_needed;
    if (player_.inventory["coal"] == 0) player_.inventory.erase("coal");
    player_.inventory[output_item] += count;

    return {true, true, "SmeltItem", "Smelted " + std::to_string(count) + "x " + output_item + " using " + std::to_string(coal_needed) + " coal", "", {{"item", output_item}, {"count", count}}};
}

SkillResult TestWorldConnection::equipItem(const std::string& item_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!connected_) return {false, false, "EquipItem", "Not connected", "DISCONNECTED", {}};

    if (player_.inventory[item_id] <= 0) {
        return {false, false, "EquipItem", "Item not in inventory: " + item_id, "MISSING_ITEM", {}};
    }
    auto item = kb_.getItem(item_id);
    if (item && !item->armor_slot.empty()) {
        player_.equipped_armor[item->armor_slot] = item_id;
        return {true, true, "EquipItem", "Equipped armor " + item_id + " in slot " + item->armor_slot, "", {{"slot", item->armor_slot}, {"item", item_id}}};
    }
    player_.held_item = item_id;
    return {true, true, "EquipItem", "Equipped " + item_id + " in main hand", "", {{"item", item_id}}};
}

SkillResult TestWorldConnection::eatFood(const std::string& food_item) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!connected_) return {false, false, "EatFood", "Not connected", "DISCONNECTED", {}};
    if (player_.inventory[food_item] <= 0) {
        return {false, false, "EatFood", "Missing food: " + food_item, "MISSING_FOOD", {}};
    }
    auto item = kb_.getItem(food_item);
    if (!item || item->hunger_restore <= 0) {
        return {false, false, "EatFood", "Item is not edible: " + food_item, "NOT_FOOD", {}};
    }
    player_.inventory[food_item] -= 1;
    if (player_.inventory[food_item] == 0) player_.inventory.erase(food_item);
    player_.hunger = std::min(20, player_.hunger + item->hunger_restore);
    if (player_.hunger >= 18) {
        player_.health = std::min(20.0, player_.health + 4.0);
    }
    return {true, true, "EatFood", "Ate " + food_item + " (hunger=" + std::to_string(player_.hunger) + ")", "", {}};
}

SkillResult TestWorldConnection::depositToContainer(const Vec3i& chest_pos, const std::string& item_id, int count) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!connected_) return {false, false, "DepositItems", "Not connected", "DISCONNECTED", {}};
    if (getBlockUnlocked(chest_pos) != "chest") {
        return {false, false, "DepositItems", "No chest at " + chest_pos.toString(), "NO_CHEST", {}};
    }
    if (player_.inventory[item_id] < count) {
        return {false, false, "DepositItems", "Insufficient " + item_id + " to deposit", "MISSING_ITEM", {}};
    }
    player_.inventory[item_id] -= count;
    if (player_.inventory[item_id] == 0) player_.inventory.erase(item_id);
    chests_[chest_pos][item_id] += count;
    return {true, true, "DepositItems", "Deposited " + std::to_string(count) + "x " + item_id, "", {}};
}

void TestWorldConnection::setBlockExternal(const Vec3i& pos, const std::string& block_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    world_blocks_[pos] = block_id;
}

void TestWorldConnection::setPlayerHealthAndHungerExternal(double health, int hunger) {
    std::lock_guard<std::mutex> lock(mutex_);
    player_.health = health;
    player_.hunger = hunger;
}

void TestWorldConnection::giveItemExternal(const std::string& item_id, int count) {
    std::lock_guard<std::mutex> lock(mutex_);
    player_.inventory[item_id] += count;
}

std::map<std::string, int> TestWorldConnection::getChestContents(const Vec3i& chest_pos) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = chests_.find(chest_pos);
    if (it == chests_.end()) return {};
    return it->second;
}

} // namespace mcmind
