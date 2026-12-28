#pragma once

#include "core/Types.hpp"

#include <string>
#include <vector>

namespace mcmind {

class IMinecraftConnection {
public:
    virtual ~IMinecraftConnection() = default;

    virtual bool connect() = 0;
    virtual void disconnect() = 0;
    virtual bool isConnected() const = 0;

    // Transparently identifies whether this backend is a live Minecraft Java server or a local test harness.
    virtual std::string backendName() const = 0;
    virtual bool isLiveMinecraftServer() const = 0;
    virtual std::string minecraftVersion() const = 0;

    // Structured text/state observations (strictly non-visual).
    virtual PlayerState getPlayerState() const = 0;
    virtual std::vector<ObservedBlock> getBlocksInRadius(int radius) const = 0;
    virtual std::vector<EntityInfo> getNearbyEntities(int radius) const = 0;
    virtual std::string getBlockAt(const Vec3i& pos) const = 0;

    // Verified gameplay primitives.
    virtual SkillResult moveToStep(const Vec3i& next_pos) = 0;
    virtual SkillResult mineBlock(const Vec3i& pos) = 0;
    virtual SkillResult placeBlock(const Vec3i& pos, const std::string& block_item) = 0;
    virtual SkillResult craftItem(const std::string& item_id, int count) = 0;
    virtual SkillResult smeltItem(const std::string& output_item, int count) = 0;
    virtual SkillResult equipItem(const std::string& item_id) = 0;
    virtual SkillResult eatFood(const std::string& food_item) = 0;
    virtual SkillResult depositToContainer(const Vec3i& chest_pos, const std::string& item_id, int count) = 0;
};

} // namespace mcmind
