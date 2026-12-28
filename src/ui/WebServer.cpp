#include "ui/WebServer.hpp"
#include "core/Logger.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <sstream>
#include <nlohmann/json.hpp>

namespace mcmind {

namespace {
constexpr std::size_t kMaxHttpRequestBytes = 65536;

std::string toLowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}
} // namespace

WebServer::WebServer(TaskOrchestrator& orchestrator,
                     QwenClient& qwen,
                     SharedKnowledgeStore& shared_store,
                     ConversationEngine& conv)
    : orchestrator_(orchestrator),
      qwen_(qwen),
      shared_store_(shared_store),
      conv_(conv) {}

WebServer::~WebServer() {
    stop();
}

bool WebServer::start(uint16_t port) {
    if (running_.load()) return true;

    listen_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd_ < 0) {
        Logger::instance().error("WebServer", "Failed to create listening socket");
        return false;
    }

    int opt = 1;
    ::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY; // Bind 0.0.0.0 (required for Render Web Services)
    addr.sin_port = htons(port);

    if (::bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        Logger::instance().error("WebServer", "Failed to bind 0.0.0.0:" + std::to_string(port));
        ::close(listen_fd_);
        listen_fd_ = -1;
        return false;
    }

    sockaddr_in actual{};
    socklen_t len = sizeof(actual);
    if (::getsockname(listen_fd_, reinterpret_cast<sockaddr*>(&actual), &len) == 0) {
        bound_port_.store(ntohs(actual.sin_port));
    } else {
        bound_port_.store(port);
    }

    if (::listen(listen_fd_, 32) != 0) {
        Logger::instance().error("WebServer", "Failed to listen on socket");
        ::close(listen_fd_);
        listen_fd_ = -1;
        return false;
    }

    running_.store(true);
    accept_thread_ = std::thread(&WebServer::acceptLoop, this);
    Logger::instance().info("WebServer", "Listening on http://0.0.0.0:" + std::to_string(bound_port_.load()));
    return true;
}

void WebServer::stop() {
    if (!running_.exchange(false)) return;
    if (listen_fd_ >= 0) {
        ::shutdown(listen_fd_, SHUT_RDWR);
        ::close(listen_fd_);
        listen_fd_ = -1;
    }
    if (accept_thread_.joinable()) {
        accept_thread_.join();
    }
}

void WebServer::wait() {
    if (accept_thread_.joinable()) {
        accept_thread_.join();
    }
}

void WebServer::acceptLoop() {
    while (running_.load()) {
        pollfd pfd{};
        pfd.fd = listen_fd_;
        pfd.events = POLLIN;
        int rc = ::poll(&pfd, 1, 200);
        if (rc <= 0) continue;

        sockaddr_in client_addr{};
        socklen_t client_len = sizeof(client_addr);
        int cfd = ::accept(listen_fd_, reinterpret_cast<sockaddr*>(&client_addr), &client_len);
        if (cfd < 0) continue;

        handleClient(cfd);
        ::close(cfd);
    }
}

std::string WebServer::buildHttpResponse(int status_code,
                                         const std::string& status_text,
                                         const std::string& content_type,
                                         const std::string& body) {
    std::ostringstream oss;
    oss << "HTTP/1.1 " << status_code << " " << status_text << "\r\n"
        << "Content-Type: " << content_type << "\r\n"
        << "Content-Length: " << body.size() << "\r\n"
        << "Access-Control-Allow-Origin: *\r\n"
        << "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
        << "Access-Control-Allow-Headers: Content-Type\r\n"
        << "Connection: close\r\n\r\n"
        << body;
    return oss.str();
}

std::string WebServer::buildStatusJson() const {
    auto snap = orchestrator_.statusSnapshot();
    nlohmann::json j{
        {"app", "MinecraftLLM"},
        {"model", qwen_.config().model_id},
        {"text_only", true},
        {"llm_endpoint", qwen_.config().base_url},
        {"minecraft_connected", snap.connected},
        {"minecraft_backend", snap.backend_name},
        {"live_minecraft_server", snap.live_minecraft_server},
        {"gameplay_state", toString(snap.state)},
        {"objective", snap.objective},
        {"completed_steps", snap.completed_steps},
        {"total_steps", snap.total_steps},
        {"current_step", snap.current_step_description},
        {"player_pos", snap.player.position.toBlockPos().toString()},
        {"health", snap.player.health},
        {"hunger", snap.player.hunger},
        {"inventory", snap.player.inventory},
        {"equipped_armor", snap.player.equipped_armor},
        {"shared_verified_count", shared_store_.countByStatus(KnowledgeStatus::VERIFIED)},
        {"shared_unverified_count", shared_store_.countByStatus(KnowledgeStatus::UNVERIFIED)},
        {"global_contribution_opt_in", conv_.isGlobalContributionEnabled()},
        {"sync_scope", shared_store_.deploymentScopeDescription()}
    };
    return j.dump();
}

std::string WebServer::handleChatApi(const std::string& body) {
    nlohmann::json req;
    try {
        req = nlohmann::json::parse(body);
    } catch (...) {
        return buildHttpResponse(400, "Bad Request", "application/json",
                                 R"({"error":"Request body must be valid JSON with a 'message' string."})");
    }

    if (!req.is_object() || !req.contains("message") || !req["message"].is_string()) {
        return buildHttpResponse(400, "Bad Request", "application/json",
                                 R"({"error":"Missing required string field 'message'."})");
    }

    std::string msg = req["message"].get<std::string>();
    std::lock_guard<std::mutex> lock(api_mutex_);

    nlohmann::json resp;
    if (msg == "/status") {
        resp = {
            {"reply", "Status updated."},
            {"intent", "GAMEPLAY_STATUS_QUERY"},
            {"mode", "HYBRID"},
            {"interrupted_gameplay", false},
            {"status", nlohmann::json::parse(buildStatusJson())}
        };
    } else if (msg.rfind("/start ", 0) == 0) {
        std::string obj = msg.substr(7);
        bool ok = orchestrator_.startObjective(obj);
        resp = {
            {"reply", ok ? ("Started autonomous objective in background: " + obj) : "Unable to start objective."},
            {"intent", "NEW_GAMEPLAY_OBJECTIVE"},
            {"mode", "MINECRAFT"},
            {"interrupted_gameplay", true},
            {"status", nlohmann::json::parse(buildStatusJson())}
        };
    } else if (msg == "/pause") {
        orchestrator_.pause();
        resp = {
            {"reply", "Paused autonomous gameplay."},
            {"intent", "PAUSE_OR_STOP"},
            {"mode", "HYBRID"},
            {"interrupted_gameplay", true},
            {"status", nlohmann::json::parse(buildStatusJson())}
        };
    } else if (msg == "/resume") {
        orchestrator_.resume();
        resp = {
            {"reply", "Resumed autonomous gameplay."},
            {"intent", "MODIFY_OBJECTIVE"},
            {"mode", "HYBRID"},
            {"interrupted_gameplay", false},
            {"status", nlohmann::json::parse(buildStatusJson())}
        };
    } else if (msg == "/stop") {
        orchestrator_.stopAndCancel();
        resp = {
            {"reply", "Stopped active gameplay immediately."},
            {"intent", "PAUSE_OR_STOP"},
            {"mode", "HYBRID"},
            {"interrupted_gameplay", true},
            {"status", nlohmann::json::parse(buildStatusJson())}
        };
    } else if (msg == "/share on") {
        conv_.setGlobalContributionEnabled(true);
        resp = {
            {"reply", "Global Minecraft knowledge contributions ENABLED (strict PII & validation enforced)."},
            {"intent", "CONTRIBUTE_GLOBAL_KNOWLEDGE"},
            {"mode", "CHAT"},
            {"interrupted_gameplay", false},
            {"status", nlohmann::json::parse(buildStatusJson())}
        };
    } else if (msg == "/share off") {
        conv_.setGlobalContributionEnabled(false);
        resp = {
            {"reply", "Global Minecraft knowledge contributions DISABLED."},
            {"intent", "CONTRIBUTE_GLOBAL_KNOWLEDGE"},
            {"mode", "CHAT"},
            {"interrupted_gameplay", false},
            {"status", nlohmann::json::parse(buildStatusJson())}
        };
    } else {
        auto turn = conv_.handleMessage(msg);
        resp = {
            {"reply", turn.reply},
            {"intent", toString(turn.intent)},
            {"mode", toString(turn.mode_used)},
            {"interrupted_gameplay", turn.interrupted_gameplay},
            {"status", nlohmann::json::parse(buildStatusJson())}
        };
    }

    return buildHttpResponse(200, "OK", "application/json", resp.dump());
}

void WebServer::handleClient(int client_fd) {
    timeval tv{};
    tv.tv_sec = 5;
    tv.tv_usec = 0;
    ::setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    std::string raw;
    raw.reserve(4096);
    char buf[4096];
    std::size_t header_end = std::string::npos;
    std::size_t content_length = 0;

    while (raw.size() < kMaxHttpRequestBytes) {
        ssize_t n = ::recv(client_fd, buf, sizeof(buf), 0);
        if (n <= 0) break;
        raw.append(buf, static_cast<std::size_t>(n));

        if (header_end == std::string::npos) {
            header_end = raw.find("\r\n\r\n");
            if (header_end != std::string::npos) {
                std::istringstream hss(raw.substr(0, header_end));
                std::string line;
                std::getline(hss, line); // request line
                while (std::getline(hss, line)) {
                    auto colon = line.find(':');
                    if (colon != std::string::npos) {
                        std::string k = toLowerAscii(line.substr(0, colon));
                        if (k == "content-length") {
                            try {
                                content_length = static_cast<std::size_t>(std::stoul(line.substr(colon + 1)));
                            } catch (...) {
                                content_length = 0;
                            }
                        }
                    }
                }
            }
        }
        if (header_end != std::string::npos && raw.size() >= header_end + 4 + content_length) {
            break;
        }
    }

    if (header_end == std::string::npos) return;

    std::istringstream req_line(raw.substr(0, raw.find("\r\n")));
    std::string method, path;
    req_line >> method >> path;
    auto qpos = path.find('?');
    if (qpos != std::string::npos) path = path.substr(0, qpos);

    std::string body = raw.substr(header_end + 4, content_length);
    std::string response;

    if (method == "OPTIONS") {
        response = buildHttpResponse(204, "No Content", "text/plain", "");
    } else if ((method == "GET" || method == "HEAD") && path == "/health") {
        nlohmann::json h{
            {"status", "ok"},
            {"app", "MinecraftLLM"},
            {"model", qwen_.config().model_id},
            {"text_only", true}
        };
        response = buildHttpResponse(200, "OK", "application/json", method == "HEAD" ? "" : h.dump());
    } else if (method == "GET" && path == "/api/status") {
        response = buildHttpResponse(200, "OK", "application/json", buildStatusJson());
    } else if (method == "POST" && path == "/api/chat") {
        response = handleChatApi(body);
    } else if ((method == "GET" || method == "HEAD") && (path == "/" || path == "/index.html")) {
        response = buildHttpResponse(200, "OK", "text/html; charset=utf-8", method == "HEAD" ? "" : indexHtml());
    } else {
        response = buildHttpResponse(404, "Not Found", "application/json", R"({"error":"Not found"})");
    }

    const char* ptr = response.data();
    std::size_t remaining = response.size();
    while (remaining > 0) {
        ssize_t sent = ::send(client_fd, ptr, remaining, 0);
        if (sent <= 0) break;
        ptr += sent;
        remaining -= static_cast<std::size_t>(sent);
    }
}

std::string WebServer::indexHtml() {
    return R"HTML(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>MinecraftLLM — Text-to-Text AI</title>
<style>
  :root { color-scheme: dark; --bg: #0f1419; --card: #18202a; --border: #2a3644; --accent: #3ddc84; --text: #e6edf3; --muted: #8b9bb0; }
  * { box-sizing: border-box; }
  body { margin: 0; font-family: system-ui, -apple-system, Segoe UI, Roboto, sans-serif; background: var(--bg); color: var(--text); display: flex; flex-direction: column; min-height: 100vh; }
  header { padding: 14px 20px; border-bottom: 1px solid var(--border); display: flex; flex-wrap: wrap; justify-content: space-between; align-items: center; gap: 10px; background: var(--card); }
  .brand { font-weight: 700; font-size: 1.1rem; display: flex; align-items: center; gap: 8px; }
  .pill { font-size: 0.78rem; padding: 3px 9px; border-radius: 999px; background: #1f2b38; border: 1px solid var(--border); color: var(--accent); }
  .meta { font-size: 0.82rem; color: var(--muted); }
  main { flex: 1; max-width: 860px; width: 100%; margin: 0 auto; padding: 18px; display: flex; flex-direction: column; gap: 12px; }
  .quick { display: flex; flex-wrap: wrap; gap: 8px; }
  .quick button { background: var(--card); color: var(--text); border: 1px solid var(--border); padding: 6px 11px; border-radius: 8px; cursor: pointer; font-size: 0.83rem; }
  .quick button:hover { border-color: var(--accent); }
  #log { flex: 1; min-height: 360px; max-height: 62vh; overflow-y: auto; background: var(--card); border: 1px solid var(--border); border-radius: 12px; padding: 14px; display: flex; flex-direction: column; gap: 10px; }
  .msg { padding: 10px 13px; border-radius: 10px; line-height: 1.45; white-space: pre-wrap; max-width: 90%; }
  .user { align-self: flex-end; background: #1f3b2e; border: 1px solid #2e6049; }
  .bot { align-self: flex-start; background: #121922; border: 1px solid var(--border); }
  .tag { font-size: 0.72rem; color: var(--muted); margin-bottom: 4px; }
  form { display: flex; gap: 10px; }
  input { flex: 1; padding: 12px 14px; border-radius: 10px; border: 1px solid var(--border); background: var(--card); color: var(--text); font-size: 0.95rem; }
  button[type="submit"] { padding: 12px 18px; border-radius: 10px; border: none; background: var(--accent); color: #0b1610; font-weight: 700; cursor: pointer; }
</style>
</head>
<body>
<header>
  <div class="brand">MinecraftLLM <span class="pill">Text-to-Text · Qwen3.5-9B</span></div>
  <div class="meta" id="statusBar">Loading status...</div>
</header>
<main>
  <div class="quick">
    <button onclick="sendMsg('How do villagers work in Minecraft 1.21.4?')">Ask: Villagers</button>
    <button onclick="sendMsg('/start Get iron armor')">/start Get iron armor</button>
    <button onclick="sendMsg('/start Build a starter base')">/start Starter base</button>
    <button onclick="sendMsg('/status')">/status</button>
    <button onclick="sendMsg('/stop')">/stop</button>
  </div>
  <div id="log"></div>
  <form id="chatForm">
    <input id="msgInput" placeholder="Chat naturally, ask Minecraft questions, or type /start <objective>..." autocomplete="off" required>
    <button type="submit">Send</button>
  </form>
</main>
<script>
const log = document.getElementById('log');
const statusBar = document.getElementById('statusBar');
const input = document.getElementById('msgInput');
function addMsg(role, text, meta) {
  const div = document.createElement('div');
  div.className = 'msg ' + role;
  if (meta) { const t = document.createElement('div'); t.className = 'tag'; t.textContent = meta; div.appendChild(t); }
  const b = document.createElement('div'); b.textContent = text; div.appendChild(b);
  log.appendChild(div); log.scrollTop = log.scrollHeight;
}
function renderStatus(s) {
  if (!s) return;
  statusBar.textContent = `State: ${s.gameplay_state} | Pos: ${s.player_pos} | HP: ${s.health}/20 | Shared KB: ${s.shared_verified_count} verified`;
}
async function refreshStatus() {
  try { const r = await fetch('/api/status'); renderStatus(await r.json()); } catch {}
}
async function sendMsg(text) {
  addMsg('user', text);
  try {
    const r = await fetch('/api/chat', { method: 'POST', headers: {'Content-Type':'application/json'}, body: JSON.stringify({message: text}) });
    const d = await r.json();
    addMsg('bot', d.reply || d.error || 'No response', `${d.intent || ''} · mode=${d.mode || ''} · interrupted=${d.interrupted_gameplay ? 'yes' : 'no'}`);
    renderStatus(d.status);
  } catch (e) { addMsg('bot', 'Request failed: ' + e.message); }
}
document.getElementById('chatForm').addEventListener('submit', e => {
  e.preventDefault();
  const v = input.value.trim(); if (!v) return;
  input.value = ''; sendMsg(v);
});
refreshStatus();
setInterval(refreshStatus, 4000);
</script>
</body>
</html>)HTML";
}

} // namespace mcmind
