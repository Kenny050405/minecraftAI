#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace mcmind {

struct ServerStatusResponse {
    bool reachable = false;
    std::string raw_json;
    std::string version_name;
    int protocol_version = -1;
    int online_players = 0;
    int max_players = 0;
    std::string description;
    std::string error;
    int64_t ping_ms = 0;
};

class McProtocol {
public:
    static std::vector<uint8_t> encodeVarInt(int32_t value);
    static std::optional<std::pair<int32_t, std::size_t>> decodeVarInt(const std::vector<uint8_t>& buf, std::size_t offset = 0);

    static std::vector<uint8_t> encodeString(const std::string& s);
    static std::vector<uint8_t> framePacket(int32_t packet_id, const std::vector<uint8_t>& payload);

    // Builds standard Minecraft Java Edition Handshake packet (ID 0x00).
    // next_state: 1 = Status, 2 = Login.
    static std::vector<uint8_t> buildHandshakePacket(int32_t protocol_version,
                                                     const std::string& host,
                                                     uint16_t port,
                                                     int32_t next_state);

    // Builds Status Request packet (ID 0x00, empty payload).
    static std::vector<uint8_t> buildStatusRequestPacket();

    // Performs a real TCP Server List Ping against an authorized Minecraft Java server.
    static ServerStatusResponse probeServerStatus(const std::string& host,
                                                  uint16_t port,
                                                  int32_t protocol_version,
                                                  int timeout_ms = 2000);
};

} // namespace mcmind
