#pragma once

#include "minecraft/KnowledgeBase.hpp"
#include "networking/IMinecraftConnection.hpp"

#include <map>
#include <mutex>
#include <unordered_map>

namespace mcmind {

// Deterministic local 3D voxel test harness explicitly labeled as non-live.
// Enforces Minecraft 1.21.4 block geometry, tool-tier requirements, crafting tables,
// furnace smelting fuel math, armor equipping, hazards, and container storage.
class TestWorldConnection : public IMinecraftConnection {
public:
    explicit TestWorldConnection(const KnowledgeBase& kb, std::string version = "1.21.4");

    bool connect() override;
    void disconnect() override;
    bool isConnected() const override;

    std::string backendName() const override { return "TestWorldHarness(LocalDeterministicVoxelSim)"; }
    bool isLiveMinecraftServer() const override { return false; }
    std::string minecraftVersion() const override { return version_; }

    PlayerState getPlayerState() const override;
    std::vector<ObservedBlock> getBlocksInRadius(int radius) const override;
    std::vector<EntityInfo> getNearbyEntities(int radius) const override;
    std::string getBlockAt(const Vec3i& pos) const override;

    SkillResult moveToStep(const Vec3i& next_pos) override;
    SkillResult mineBlock(const Vec3i& pos) override;
    SkillResult placeBlock(const Vec3i& pos, const std::string& block_item) override;
    SkillResult craftItem(const std::string& item_id, int count) override;
    SkillResult smeltItem(const std::string& output_item, int count) override;
    SkillResult equipItem(const std::string& item_id) override;
    SkillResult eatFood(const std::string& food_item) override;
    SkillResult depositToContainer(const Vec3i& chest_pos, const std::string& item_id, int count) override;

    // Test harness mutation helpers for offline-change / restart-recovery tests.
    void setBlockExternal(const Vec3i& pos, const std::string& block_id);
    void setPlayerHealthAndHungerExternal(double health, int hunger);
    void giveItemExternal(const std::string& item_id, int count);
    std::map<std::string, int> getChestContents(const Vec3i& chest_pos) const;

private:
    void generateDefaultSurvivalWorld();
    bool hasNearbyBlockUnlocked(const std::string& block_id, int radius) const;
    std::string getBlockUnlocked(const Vec3i& pos) const;

    const KnowledgeBase& kb_;
    std::string version_;
    mutable std::mutex mutex_;
    bool connected_ = false;
    PlayerState player_;
    std::unordered_map<Vec3i, std::string, Vec3iHash> world_blocks_;
    std::map<Vec3i, std::map<std::string, int>> chests_;
    std::vector<EntityInfo> entities_;
};

} // namespace mcmind
