#include "networking/McProtocol.hpp"
#include "core/Types.hpp"

#include <arpa/inet.h>
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <nlohmann/json.hpp>

namespace mcmind {

std::vector<uint8_t> McProtocol::encodeVarInt(int32_t value) {
    uint32_t u = static_cast<uint32_t>(value);
    std::vector<uint8_t> out;
    do {
        uint8_t temp = static_cast<uint8_t>(u & 0x7Fu);
        u >>= 7;
        if (u != 0) temp |= 0x80u;
        out.push_back(temp);
    } while (u != 0);
    return out;
}

std::optional<std::pair<int32_t, std::size_t>> McProtocol::decodeVarInt(const std::vector<uint8_t>& buf, std::size_t offset) {
    int32_t num_read = 0;
    int32_t result = 0;
    while (offset + static_cast<std::size_t>(num_read) < buf.size()) {
        uint8_t read = buf[offset + static_cast<std::size_t>(num_read)];
        int32_t val = static_cast<int32_t>(read & 0x7Fu);
        result |= (val << (7 * num_read));
        ++num_read;
        if (num_read > 5) return std::nullopt;
        if ((read & 0x80u) == 0) {
            return std::make_pair(result, static_cast<std::size_t>(num_read));
        }
    }
    return std::nullopt;
}

std::vector<uint8_t> McProtocol::encodeString(const std::string& s) {
    auto out = encodeVarInt(static_cast<int32_t>(s.size()));
    out.insert(out.end(), s.begin(), s.end());
    return out;
}

std::vector<uint8_t> McProtocol::framePacket(int32_t packet_id, const std::vector<uint8_t>& payload) {
    auto id_bytes = encodeVarInt(packet_id);
    std::vector<uint8_t> body;
    body.reserve(id_bytes.size() + payload.size());
    body.insert(body.end(), id_bytes.begin(), id_bytes.end());
    body.insert(body.end(), payload.begin(), payload.end());

    auto len_bytes = encodeVarInt(static_cast<int32_t>(body.size()));
    std::vector<uint8_t> framed;
    framed.reserve(len_bytes.size() + body.size());
    framed.insert(framed.end(), len_bytes.begin(), len_bytes.end());
    framed.insert(framed.end(), body.begin(), body.end());
    return framed;
}

std::vector<uint8_t> McProtocol::buildHandshakePacket(int32_t protocol_version,
                                                      const std::string& host,
                                                      uint16_t port,
                                                      int32_t next_state) {
    std::vector<uint8_t> payload;
    auto proto = encodeVarInt(protocol_version);
    auto addr = encodeString(host);
    auto state = encodeVarInt(next_state);
    payload.insert(payload.end(), proto.begin(), proto.end());
    payload.insert(payload.end(), addr.begin(), addr.end());
    payload.push_back(static_cast<uint8_t>((port >> 8) & 0xFFu));
    payload.push_back(static_cast<uint8_t>(port & 0xFFu));
    payload.insert(payload.end(), state.begin(), state.end());
    return framePacket(0x00, payload);
}

std::vector<uint8_t> McProtocol::buildStatusRequestPacket() {
    return framePacket(0x00, {});
}

ServerStatusResponse McProtocol::probeServerStatus(const std::string& host,
                                                   uint16_t port,
                                                   int32_t protocol_version,
                                                   int timeout_ms) {
    ServerStatusResponse resp;
    int64_t t0 = nowEpochMs();

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    std::string port_str = std::to_string(port);
    if (getaddrinfo(host.c_str(), port_str.c_str(), &hints, &res) != 0 || !res) {
        resp.error = "DNS resolution failed for host: " + host;
        return resp;
    }

    int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0) {
        freeaddrinfo(res);
        resp.error = "Failed to create TCP socket";
        return resp;
    }

    int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);

    int conn_ret = connect(fd, res->ai_addr, res->ai_addrlen);
    freeaddrinfo(res);
    if (conn_ret < 0 && errno != EINPROGRESS) {
        close(fd);
        resp.error = "Connection refused or unreachable";
        return resp;
    }

    pollfd pfd{};
    pfd.fd = fd;
    pfd.events = POLLOUT;
    if (poll(&pfd, 1, timeout_ms) <= 0) {
        close(fd);
        resp.error = "Connection timed out";
        return resp;
    }

    int so_error = 0;
    socklen_t len = sizeof(so_error);
    getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_error, &len);
    if (so_error != 0) {
        close(fd);
        resp.error = std::string("Socket connect failed: ") + std::strerror(so_error);
        return resp;
    }

    auto hs = buildHandshakePacket(protocol_version, host, port, 1);
    auto sr = buildStatusRequestPacket();
    std::vector<uint8_t> outgoing;
    outgoing.insert(outgoing.end(), hs.begin(), hs.end());
    outgoing.insert(outgoing.end(), sr.begin(), sr.end());

    ssize_t sent = send(fd, outgoing.data(), outgoing.size(), 0);
    if (sent != static_cast<ssize_t>(outgoing.size())) {
        close(fd);
        resp.error = "Failed to send handshake/status packets";
        return resp;
    }

    std::vector<uint8_t> incoming;
    uint8_t chunk[4096];
    pfd.events = POLLIN;
    while (poll(&pfd, 1, timeout_ms) > 0) {
        ssize_t n = recv(fd, chunk, sizeof(chunk), 0);
        if (n <= 0) break;
        incoming.insert(incoming.end(), chunk, chunk + n);
        auto pkt_len = decodeVarInt(incoming, 0);
        if (pkt_len && incoming.size() >= pkt_len->second + static_cast<std::size_t>(pkt_len->first)) {
            break;
        }
    }
    close(fd);
    resp.ping_ms = nowEpochMs() - t0;

    auto pkt_len = decodeVarInt(incoming, 0);
    if (!pkt_len) {
        resp.error = "No valid VarInt status response received";
        return resp;
    }
    std::size_t pos = pkt_len->second;
    auto pkt_id = decodeVarInt(incoming, pos);
    if (!pkt_id || pkt_id->first != 0x00) {
        resp.error = "Unexpected status packet ID";
        return resp;
    }
    pos += pkt_id->second;
    auto json_len = decodeVarInt(incoming, pos);
    if (!json_len || pos + json_len->second + static_cast<std::size_t>(json_len->first) > incoming.size()) {
        resp.error = "Truncated status JSON string";
        return resp;
    }
    pos += json_len->second;
    resp.raw_json.assign(reinterpret_cast<const char*>(incoming.data() + pos),
                         static_cast<std::size_t>(json_len->first));
    resp.reachable = true;

    try {
        auto j = nlohmann::json::parse(resp.raw_json);
        if (j.contains("version")) {
            resp.version_name = j["version"].value("name", "");
            resp.protocol_version = j["version"].value("protocol", -1);
        }
        if (j.contains("players")) {
            resp.online_players = j["players"].value("online", 0);
            resp.max_players = j["players"].value("max", 0);
        }
        if (j.contains("description")) {
            if (j["description"].is_string()) {
                resp.description = j["description"].get<std::string>();
            } else if (j["description"].is_object()) {
                resp.description = j["description"].value("text", "");
            }
        }
    } catch (const std::exception& e) {
        resp.error = std::string("Status JSON parse error: ") + e.what();
    }
    return resp;
}

} // namespace mcmind
