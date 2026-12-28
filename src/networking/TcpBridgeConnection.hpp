#pragma once

#include "core/Config.hpp"
#include "networking/IMinecraftConnection.hpp"

#include <mutex>
#include <string>

namespace mcmind {

// Connects over POSIX TCP using newline-delimited JSON (NDJSON) to a minimal
// Fabric/Paper/Spigot bridge mod running on an authorized Minecraft Java server.
class TcpBridgeConnection : public IMinecraftConnection {
public:
    explicit TcpBridgeConnection(MinecraftConfig config);
    ~TcpBridgeConnection() override;

    bool connect() override;
    void disconnect() override;
    bool isConnected() const override;

    std::string backendName() const override { return "TcpBridge(MinecraftJava)"; }
    bool isLiveMinecraftServer() const override { return true; }
    std::string minecraftVersion() const override { return config_.version; }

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

    std::string lastError() const;

private:
    nlohmann::json sendRpc(const nlohmann::json& req) const;

    MinecraftConfig config_;
    mutable std::mutex io_mutex_;
    mutable int sock_fd_ = -1;
    mutable std::string last_error_;
};

} // namespace mcmind
