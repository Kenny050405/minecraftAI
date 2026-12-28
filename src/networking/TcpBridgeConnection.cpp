#include "networking/TcpBridgeConnection.hpp"
#include "core/Logger.hpp"

#include <arpa/inet.h>
#include <cstring>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

namespace mcmind {

TcpBridgeConnection::TcpBridgeConnection(MinecraftConfig config) : config_(std::move(config)) {}

TcpBridgeConnection::~TcpBridgeConnection() {
    disconnect();
}

bool TcpBridgeConnection::connect() {
    std::lock_guard<std::mutex> lock(io_mutex_);
    if (sock_fd_ >= 0) return true;

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    std::string port_str = std::to_string(config_.bridge_port);
    if (getaddrinfo(config_.host.c_str(), port_str.c_str(), &hints, &res) != 0 || !res) {
        last_error_ = "Failed to resolve bridge host: " + config_.host;
        return false;
    }

    int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0) {
        freeaddrinfo(res);
        last_error_ = "Failed to create TCP bridge socket";
        return false;
    }

    timeval tv{};
    tv.tv_sec = 2;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    if (::connect(fd, res->ai_addr, res->ai_addrlen) < 0) {
        last_error_ = std::string("TCP bridge connect failed: ") + std::strerror(errno);
        close(fd);
        freeaddrinfo(res);
        return false;
    }
    freeaddrinfo(res);
    sock_fd_ = fd;

    // Version handshake
    nlohmann::json hs = {
        {"op", "handshake"},
        {"minecraft_version", config_.version},
        {"protocol_version", config_.protocol_version},
        {"username", config_.username},
        {"respect_server_rules", config_.respect_server_rules}
    };
    auto line = hs.dump() + "\n";
    if (send(sock_fd_, line.data(), line.size(), 0) != static_cast<ssize_t>(line.size())) {
        last_error_ = "Failed sending bridge handshake";
        close(sock_fd_);
        sock_fd_ = -1;
        return false;
    }

    std::string reply;
    char ch = 0;
    while (recv(sock_fd_, &ch, 1, 0) == 1) {
        if (ch == '\n') break;
        reply.push_back(ch);
    }

    try {
        auto resp = nlohmann::json::parse(reply);
        if (!resp.value("ok", false)) {
            last_error_ = "Bridge handshake rejected: " + resp.value("error", "unknown");
            close(sock_fd_);
            sock_fd_ = -1;
            return false;
        }
        std::string server_ver = resp.value("minecraft_version", "");
        if (!server_ver.empty() && server_ver != config_.version) {
            last_error_ = "Version mismatch: configured " + config_.version + " vs bridge " + server_ver;
            close(sock_fd_);
            sock_fd_ = -1;
            return false;
        }
    } catch (const std::exception& e) {
        last_error_ = std::string("Invalid bridge handshake JSON: ") + e.what();
        close(sock_fd_);
        sock_fd_ = -1;
        return false;
    }

    Logger::instance().info("TcpBridgeConnection", "Connected to Minecraft Java bridge at " + config_.host + ":" + port_str);
    return true;
}

void TcpBridgeConnection::disconnect() {
    std::lock_guard<std::mutex> lock(io_mutex_);
    if (sock_fd_ >= 0) {
        close(sock_fd_);
        sock_fd_ = -1;
    }
}

bool TcpBridgeConnection::isConnected() const {
    std::lock_guard<std::mutex> lock(io_mutex_);
    return sock_fd_ >= 0;
}

std::string TcpBridgeConnection::lastError() const {
    std::lock_guard<std::mutex> lock(io_mutex_);
    return last_error_;
}

nlohmann::json TcpBridgeConnection::sendRpc(const nlohmann::json& req) const {
    std::lock_guard<std::mutex> lock(io_mutex_);
    if (sock_fd_ < 0) {
        return {{"ok", false}, {"error", "Not connected to bridge"}};
    }
    std::string line = req.dump() + "\n";
    if (send(sock_fd_, line.data(), line.size(), 0) != static_cast<ssize_t>(line.size())) {
        last_error_ = "Bridge send failed";
        return {{"ok", false}, {"error", last_error_}};
    }
    std::string reply;
    char ch = 0;
    while (recv(sock_fd_, &ch, 1, 0) == 1) {
        if (ch == '\n') break;
        reply.push_back(ch);
    }
    if (reply.empty()) {
        last_error_ = "Bridge closed connection or timed out";
        return {{"ok", false}, {"error", last_error_}};
    }
    try {
        return nlohmann::json::parse(reply);
    } catch (const std::exception& e) {
        last_error_ = std::string("Bridge JSON parse error: ") + e.what();
        return {{"ok", false}, {"error", last_error_}};
    }
}

PlayerState TcpBridgeConnection::getPlayerState() const {
    PlayerState ps;
    auto resp = sendRpc({{"op", "get_player_state"}});
    if (!resp.value("ok", false) || !resp.contains("state")) return ps;
    const auto& s = resp["state"];
    ps.position.x = s.value("x", 0.0);
    ps.position.y = s.value("y", 64.0);
    ps.position.z = s.value("z", 0.0);
    ps.health = s.value("health", 20.0);
    ps.hunger = s.value("hunger", 20);
    ps.dimension = s.value("dimension", "minecraft:overworld");
    if (s.contains("inventory") && s["inventory"].is_object()) {
        for (auto& [k, v] : s["inventory"].items()) {
            ps.inventory[k] = v.get<int>();
        }
    }
    return ps;
}

std::vector<ObservedBlock> TcpBridgeConnection::getBlocksInRadius(int radius) const {
    std::vector<ObservedBlock> out;
    auto resp = sendRpc({{"op", "get_blocks"}, {"radius", radius}});
    if (!resp.value("ok", false) || !resp.contains("blocks")) return out;
    int64_t ts = nowEpochMs();
    for (const auto& b : resp["blocks"]) {
        ObservedBlock ob;
        ob.pos = {b.value("x", 0), b.value("y", 0), b.value("z", 0)};
        ob.block_id = b.value("id", "air");
        ob.confidence = ObservationConfidence::CONFIRMED;
        ob.observed_epoch_ms = ts;
        out.push_back(ob);
    }
    return out;
}

std::vector<EntityInfo> TcpBridgeConnection::getNearbyEntities(int radius) const {
    std::vector<EntityInfo> out;
    auto resp = sendRpc({{"op", "get_entities"}, {"radius", radius}});
    if (!resp.value("ok", false) || !resp.contains("entities")) return out;
    for (const auto& e : resp["entities"]) {
        EntityInfo ei;
        ei.id = e.value("id", "");
        ei.type = e.value("type", "");
        ei.position = {e.value("x", 0.0), e.value("y", 0.0), e.value("z", 0.0)};
        ei.health = e.value("health", 20.0);
        ei.hostile = e.value("hostile", false);
        out.push_back(ei);
    }
    return out;
}

std::string TcpBridgeConnection::getBlockAt(const Vec3i& pos) const {
    auto resp = sendRpc({{"op", "get_block"}, {"x", pos.x}, {"y", pos.y}, {"z", pos.z}});
    return resp.value("id", "unknown");
}

namespace {
SkillResult toSkillResult(const std::string& skill, const nlohmann::json& resp) {
    SkillResult r;
    r.skill = skill;
    r.success = resp.value("ok", false);
    r.verified = resp.value("verified", r.success);
    r.message = resp.value("message", resp.value("error", ""));
    r.failure_code = r.success ? "" : resp.value("code", "BRIDGE_ERROR");
    return r;
}
} // namespace

SkillResult TcpBridgeConnection::moveToStep(const Vec3i& next_pos) {
    return toSkillResult("MoveTo", sendRpc({{"op", "move_step"}, {"x", next_pos.x}, {"y", next_pos.y}, {"z", next_pos.z}}));
}
SkillResult TcpBridgeConnection::mineBlock(const Vec3i& pos) {
    return toSkillResult("MineBlock", sendRpc({{"op", "mine_block"}, {"x", pos.x}, {"y", pos.y}, {"z", pos.z}}));
}
SkillResult TcpBridgeConnection::placeBlock(const Vec3i& pos, const std::string& block_item) {
    return toSkillResult("PlaceBlock", sendRpc({{"op", "place_block"}, {"x", pos.x}, {"y", pos.y}, {"z", pos.z}, {"item", block_item}}));
}
SkillResult TcpBridgeConnection::craftItem(const std::string& item_id, int count) {
    return toSkillResult("CraftItem", sendRpc({{"op", "craft"}, {"item", item_id}, {"count", count}}));
}
SkillResult TcpBridgeConnection::smeltItem(const std::string& output_item, int count) {
    return toSkillResult("SmeltItem", sendRpc({{"op", "smelt"}, {"item", output_item}, {"count", count}}));
}
SkillResult TcpBridgeConnection::equipItem(const std::string& item_id) {
    return toSkillResult("EquipItem", sendRpc({{"op", "equip"}, {"item", item_id}}));
}
SkillResult TcpBridgeConnection::eatFood(const std::string& food_item) {
    return toSkillResult("EatFood", sendRpc({{"op", "eat"}, {"item", food_item}}));
}
SkillResult TcpBridgeConnection::depositToContainer(const Vec3i& chest_pos, const std::string& item_id, int count) {
    return toSkillResult("DepositItems", sendRpc({{"op", "deposit"}, {"x", chest_pos.x}, {"y", chest_pos.y}, {"z", chest_pos.z}, {"item", item_id}, {"count", count}}));
}

} // namespace mcmind
