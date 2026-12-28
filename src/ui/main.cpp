#include "core/Config.hpp"
#include "core/Logger.hpp"
#include "conversation/ConversationEngine.hpp"
#include "execution/TaskOrchestrator.hpp"
#include "inference/QwenClient.hpp"
#include "memory/PrivateMemoryStore.hpp"
#include "minecraft/KnowledgeBase.hpp"
#include "networking/McProtocol.hpp"
#include "networking/TcpBridgeConnection.hpp"
#include "networking/TestWorldConnection.hpp"
#include "perception/WorldPerception.hpp"
#include "shared_knowledge/SharedKnowledgeStore.hpp"
#include "ui/WebServer.hpp"

#include <csignal>
#include <cstdlib>

#include <iostream>
#include <memory>
#include <sstream>
#include <string>

using namespace mcmind;

namespace {
WebServer* g_active_server = nullptr;
void handleSignal(int) {
    if (g_active_server) g_active_server->stop();
}
} // namespace

namespace {
void printHelp() {
    std::cout << "\nCommands:\n"
              << "  /status               Show live gameplay, player vitals, inventory, model & memory status\n"
              << "  /plan                 Inspect active objective plan steps & verification status\n"
              << "  /start <objective>    Start an autonomous gameplay objective (e.g. 'Get iron armor')\n"
              << "  /replace <objective>  Cancel current objective and start a new one\n"
              << "  /pause                Pause autonomous gameplay\n"
              << "  /resume               Resume paused gameplay\n"
              << "  /stop                 Cancel active gameplay immediately\n"
              << "  /share on|off         Enable or disable global Minecraft knowledge contributions\n"
              << "  /knowledge            List verified collective Minecraft knowledge entries\n"
              << "  /pending              Review UNVERIFIED/TESTING knowledge candidates\n"
              << "  /approve <id>         Promote a reviewed candidate to VERIFIED\n"
              << "  /probe-llm            Probe Qwen/Qwen3.5-9B text-only OpenAI-compatible server\n"
              << "  /probe-mc             Send real Minecraft Java Server List Ping to configured host:port\n"
              << "  /quit                 Shutdown cleanly\n"
              << "  <any text>            Chat naturally (ordinary chat never interrupts gameplay)\n\n";
}

void printDashboard(const TaskOrchestrator& orch,
                    const QwenClient& qwen,
                    const SharedKnowledgeStore& shared,
                    const ConversationEngine& conv) {
    auto snap = orch.statusSnapshot();
    std::cout << "\n==================== MINECRAFT LLM DASHBOARD ====================\n";
    std::cout << "Model Foundation : " << qwen.config().model_id << " (TEXT-ONLY ENFORCED)\n";
    std::cout << "LLM Endpoint     : " << qwen.config().base_url << "\n";
    std::cout << "Minecraft Link   : " << (snap.connected ? "CONNECTED" : "DISCONNECTED")
              << " | " << snap.backend_name
              << (snap.live_minecraft_server ? " [LIVE SERVER]" : " [LOCAL TEST HARNESS]") << "\n";
    std::cout << "Gameplay State   : " << toString(snap.state) << "\n";
    std::cout << "Active Objective : " << (snap.objective.empty() ? "(none)" : snap.objective)
              << " [" << snap.completed_steps << "/" << snap.total_steps << " verified]\n";
    if (!snap.current_step_description.empty()) {
        std::cout << "Current Step     : " << snap.current_step_description << " (" << snap.current_skill << ")\n";
    }
    std::cout << "Player           : pos=" << snap.player.position.toBlockPos().toString()
              << " HP=" << snap.player.health << "/20 Hunger=" << snap.player.hunger << "/20\n";
    std::cout << "Armor Equipped   : ";
    if (snap.player.equipped_armor.empty()) {
        std::cout << "(none)";
    } else {
        for (const auto& [slot, item] : snap.player.equipped_armor) {
            std::cout << slot << "=" << item << " ";
        }
    }
    std::cout << "\nInventory        : ";
    if (snap.player.inventory.empty()) {
        std::cout << "(empty)";
    } else {
        for (const auto& [item, cnt] : snap.player.inventory) {
            std::cout << item << ":" << cnt << " ";
        }
    }
    std::cout << "\nShared Knowledge : VERIFIED=" << shared.countByStatus(KnowledgeStatus::VERIFIED)
              << " UNVERIFIED=" << shared.countByStatus(KnowledgeStatus::UNVERIFIED)
              << " | Global Opt-In=" << (conv.isGlobalContributionEnabled() ? "ON" : "OFF") << "\n";
    std::cout << "Sync Scope       : " << shared.deploymentScopeDescription() << "\n";
    if (!snap.last_error.empty()) {
        std::cout << "Last Error       : " << snap.last_error << "\n";
    }
    if (!snap.recent_events.empty()) {
        std::cout << "Recent Events    :\n";
        std::size_t start = snap.recent_events.size() > 4 ? snap.recent_events.size() - 4 : 0;
        for (std::size_t i = start; i < snap.recent_events.size(); ++i) {
            std::cout << "  - " << snap.recent_events[i] << "\n";
        }
    }
    std::cout << "==================================================================\n";
}
} // namespace

int main(int argc, char** argv) {
    std::string config_dir = "config";
    std::string user_id = "local_user";
    bool check_only = false;
    bool serve_http = false;
    uint16_t serve_port = 10000;
    if (const char* env_port = std::getenv("PORT"); env_port && env_port[0] != '\0') {
        try {
            int p = std::stoi(env_port);
            if (p > 0 && p <= 65535) serve_port = static_cast<uint16_t>(p);
        } catch (...) {}
    }

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--config" && i + 1 < argc) config_dir = argv[++i];
        else if (arg == "--user" && i + 1 < argc) user_id = argv[++i];
        else if (arg == "--check") check_only = true;
        else if (arg == "--serve") serve_http = true;
        else if (arg == "--port" && i + 1 < argc) {
            int p = std::stoi(argv[++i]);
            if (p > 0 && p <= 65535) serve_port = static_cast<uint16_t>(p);
        }
    }

    SystemConfig cfg;
    try {
        cfg = ConfigLoader::loadFromDirectory(config_dir);
    } catch (const std::exception& e) {
        std::cerr << "Configuration error: " << e.what() << "\n";
        return 1;
    }

    KnowledgeBase kb;
    if (!kb.loadFromFile(cfg.minecraft.knowledge_data_path)) {
        std::cerr << "Failed loading Minecraft knowledge data: " << cfg.minecraft.knowledge_data_path << "\n";
        return 1;
    }

    SharedKnowledgeStore shared_store(cfg.memory.shared_sqlite_path, cfg.memory.central_postgres_dsn);
    if (!shared_store.open()) {
        std::cerr << "Failed opening SharedKnowledgeStore SQLite DB: " << cfg.memory.shared_sqlite_path << "\n";
        return 1;
    }

    PrivateMemoryStore private_store(cfg.memory.private_db_directory, user_id, cfg.memory.private_memory_enabled);
    if (!private_store.open()) {
        std::cerr << "Failed opening PrivateMemoryStore for user: " << user_id << "\n";
        return 1;
    }

    QwenClient qwen(cfg.model);
    std::unique_ptr<IMinecraftConnection> conn;
    if (cfg.minecraft.connection_mode == "tcp_bridge") {
        conn = std::make_unique<TcpBridgeConnection>(cfg.minecraft);
    } else {
        conn = std::make_unique<TestWorldConnection>(kb, cfg.minecraft.version);
    }
    conn->connect();

    WorldPerception perception(cfg.agent.observation_stale_after_sec);
    perception.refresh(*conn, cfg.agent.max_observation_radius);

    TaskOrchestrator orchestrator(*conn, perception, kb, cfg.agent);
    ConversationEngine conv(qwen, kb, shared_store, private_store, orchestrator,
                            cfg.memory.contribute_approved_knowledge_default);

    if (check_only) {
        auto llm_health = qwen.probeServer();
        auto mc_probe = McProtocol::probeServerStatus(cfg.minecraft.host,
                                                      static_cast<uint16_t>(cfg.minecraft.port),
                                                      cfg.minecraft.protocol_version, 500);
        printDashboard(orchestrator, qwen, shared_store, conv);
        std::cout << "Qwen3.5-9B Probe : " << (llm_health.reachable ? "ONLINE" : "OFFLINE (" + llm_health.error + ")") << "\n";
        std::cout << "Live MC Probe    : " << (mc_probe.reachable ? ("ONLINE " + mc_probe.version_name) : ("OFFLINE (" + mc_probe.error + ")")) << "\n";
        return 0;
    }

    if (serve_http) {
        WebServer server(orchestrator, qwen, shared_store, conv);
        if (!server.start(serve_port)) {
            std::cerr << "Failed to bind HTTP server on 0.0.0.0:" << serve_port << "\n";
            return 1;
        }
        g_active_server = &server;
        std::signal(SIGINT, handleSignal);
        std::signal(SIGTERM, handleSignal);
        std::cout << "MinecraftLLM HTTP Web Service listening on http://0.0.0.0:" << server.boundPort()
                  << " (GET /health, GET /, POST /api/chat, GET /api/status)\n" << std::flush;
        server.wait();
        g_active_server = nullptr;
        orchestrator.stopAndCancel();
        return 0;
    }

    std::cout << "MinecraftLLM C++20 Ready (Text-Only Qwen3.5-9B Architecture | MC " << kb.version() << ")\n";
    printHelp();
    printDashboard(orchestrator, qwen, shared_store, conv);

    std::string line;
    while (true) {
        std::cout << "\n[" << user_id << "] > " << std::flush;
        if (!std::getline(std::cin, line)) break;
        if (line.empty()) continue;

        if (line == "/quit" || line == "/exit") {
            orchestrator.stopAndCancel();
            break;
        } else if (line == "/help") {
            printHelp();
        } else if (line == "/status") {
            printDashboard(orchestrator, qwen, shared_store, conv);
        } else if (line == "/plan") {
            auto plan = orchestrator.currentPlanCopy();
            if (!plan) {
                std::cout << "No active plan.\n";
            } else {
                std::cout << "Plan for \"" << plan->objective_text << "\":\n";
                for (std::size_t i = 0; i < plan->steps.size(); ++i) {
                    const auto& s = plan->steps[i];
                    std::cout << "  " << (i + 1) << ". [" << (s.verified ? "VERIFIED" : (s.completed ? "DONE" : "PENDING"))
                              << "] " << s.description << " (" << s.proposal.skill << ")\n";
                }
            }
        } else if (line.rfind("/start ", 0) == 0) {
            orchestrator.startObjective(line.substr(7));
            std::cout << "Started objective in background.\n";
        } else if (line.rfind("/replace ", 0) == 0) {
            orchestrator.replaceObjective(line.substr(9));
            std::cout << "Replaced objective.\n";
        } else if (line == "/pause") {
            orchestrator.pause();
            std::cout << "Paused.\n";
        } else if (line == "/resume") {
            orchestrator.resume();
            std::cout << "Resumed.\n";
        } else if (line == "/stop") {
            orchestrator.stopAndCancel();
            std::cout << "Stopped.\n";
        } else if (line == "/share on") {
            conv.setGlobalContributionEnabled(true);
            std::cout << "Global Minecraft knowledge contributions ENABLED (strict PII & validation enforced).\n";
        } else if (line == "/share off") {
            conv.setGlobalContributionEnabled(false);
            std::cout << "Global Minecraft knowledge contributions DISABLED (contributions remain private).\n";
        } else if (line == "/knowledge") {
            auto items = shared_store.listByStatus(KnowledgeStatus::VERIFIED);
            std::cout << "Verified Shared Knowledge (" << items.size() << "):\n";
            for (const auto& e : items) {
                std::cout << "  [" << e.id << " v" << e.version_num << " | MC " << e.minecraft_version
                          << " | conf=" << e.confidence << "] " << e.title << ": " << e.summary << "\n";
            }
        } else if (line == "/pending") {
            auto items = shared_store.listByStatus(KnowledgeStatus::UNVERIFIED);
            std::cout << "Pending UNVERIFIED Candidates (" << items.size() << "):\n";
            for (const auto& e : items) {
                std::cout << "  [" << e.id << " | MC " << e.minecraft_version << "] " << e.summary << "\n";
            }
        } else if (line.rfind("/approve ", 0) == 0) {
            std::string id = line.substr(9);
            bool ok = shared_store.transitionStatus(id, KnowledgeStatus::VERIFIED, "Reviewed and approved via CLI", 0.9, "Manual review approval");
            std::cout << (ok ? ("Promoted " + id + " to VERIFIED.\n") : ("Could not find candidate " + id + ".\n"));
        } else if (line == "/probe-llm") {
            auto h = qwen.probeServer();
            std::cout << "LLM Endpoint " << h.endpoint << ": " << (h.reachable ? "ONLINE" : "OFFLINE (" + h.error + ")") << "\n";
        } else if (line == "/probe-mc") {
            auto r = McProtocol::probeServerStatus(cfg.minecraft.host, static_cast<uint16_t>(cfg.minecraft.port), cfg.minecraft.protocol_version, 1000);
            std::cout << "Minecraft Server " << cfg.minecraft.host << ":" << cfg.minecraft.port << ": "
                      << (r.reachable ? ("ONLINE " + r.version_name + " (" + std::to_string(r.ping_ms) + "ms)") : ("OFFLINE (" + r.error + ")")) << "\n";
        } else {
            auto turn = conv.handleMessage(line);
            std::cout << "\n[MinecraftLLM | intent=" << toString(turn.intent)
                      << " | mode=" << toString(turn.mode_used)
                      << " | interrupted_gameplay=" << (turn.interrupted_gameplay ? "yes" : "no") << "]\n"
                      << turn.reply << "\n";
        }
    }

    return 0;
}
