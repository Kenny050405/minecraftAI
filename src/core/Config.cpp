#include "core/Config.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>

namespace mcmind {

namespace {
nlohmann::json readJsonFile(const std::filesystem::path& path) {
    std::ifstream ifs(path);
    if (!ifs.is_open()) {
        throw std::runtime_error("Unable to open config file: " + path.string());
    }
    nlohmann::json j;
    ifs >> j;
    return j;
}

SamplingPreset parsePreset(const nlohmann::json& j) {
    SamplingPreset p;
    p.model_name = j.value("model_name", "Qwen/Qwen3.5-9B");
    p.adapter_name = j.value("adapter_name", "");
    p.enable_thinking = j.value("enable_thinking", false);
    p.temperature = j.value("temperature", 0.7);
    p.top_p = j.value("top_p", 0.8);
    p.top_k = j.value("top_k", 20);
    p.presence_penalty = j.value("presence_penalty", 1.0);
    p.max_tokens = j.value("max_tokens", 1024);
    return p;
}
} // namespace

SystemConfig ConfigLoader::loadFromDirectory(const std::string& config_dir) {
    namespace fs = std::filesystem;
    fs::path dir(config_dir);
    SystemConfig cfg;

    // 1. model.json
    {
        auto j = readJsonFile(dir / "model.json");
        cfg.model.model_id = j.value("model_id", "Qwen/Qwen3.5-9B");
        cfg.model.text_only_enforced = j.value("text_only_enforced", true);
        cfg.model.allow_vision_inputs = j.value("allow_vision_inputs", false);
        cfg.model.allow_image_generation = j.value("allow_image_generation", false);
        if (j.contains("runtime")) {
            const auto& r = j["runtime"];
            cfg.model.backend = r.value("backend", cfg.model.backend);
            cfg.model.base_url = r.value("base_url", cfg.model.base_url);
            cfg.model.api_key_env = r.value("api_key_env", cfg.model.api_key_env);
            cfg.model.timeout_ms = r.value("timeout_ms", cfg.model.timeout_ms);
            cfg.model.max_context_tokens = r.value("max_context_tokens", cfg.model.max_context_tokens);
        }
        if (j.contains("routing")) {
            const auto& rt = j["routing"];
            if (rt.contains("chat_mode")) cfg.model.chat_mode = parsePreset(rt["chat_mode"]);
            if (rt.contains("minecraft_mode")) cfg.model.minecraft_mode = parsePreset(rt["minecraft_mode"]);
            if (rt.contains("hybrid_mode")) cfg.model.hybrid_mode = parsePreset(rt["hybrid_mode"]);
        }
    }

    // 2. agent.json
    {
        auto j = readJsonFile(dir / "agent.json");
        cfg.agent.agent_name = j.value("agent_name", cfg.agent.agent_name);
        cfg.agent.tick_interval_ms = j.value("tick_interval_ms", cfg.agent.tick_interval_ms);
        cfg.agent.max_skill_retries = j.value("max_skill_retries", cfg.agent.max_skill_retries);
        cfg.agent.stuck_threshold_ticks = j.value("stuck_threshold_ticks", cfg.agent.stuck_threshold_ticks);
        cfg.agent.default_reasoning_effort = j.value("default_reasoning_effort", cfg.agent.default_reasoning_effort);
        cfg.agent.max_observation_radius = j.value("max_observation_radius", cfg.agent.max_observation_radius);
        cfg.agent.observation_stale_after_sec = j.value("observation_stale_after_sec", cfg.agent.observation_stale_after_sec);
        cfg.agent.max_plan_steps = j.value("max_plan_steps", cfg.agent.max_plan_steps);
        cfg.agent.safe_fall_distance = j.value("safe_fall_distance", cfg.agent.safe_fall_distance);
        cfg.agent.survival_min_health = j.value("survival_min_health", cfg.agent.survival_min_health);
        cfg.agent.survival_min_hunger = j.value("survival_min_hunger", cfg.agent.survival_min_hunger);
        cfg.agent.state_checkpoint_file = j.value("state_checkpoint_file", cfg.agent.state_checkpoint_file);
    }

    // 3. minecraft.json
    {
        auto j = readJsonFile(dir / "minecraft.json");
        cfg.minecraft.edition = j.value("minecraft_edition", cfg.minecraft.edition);
        cfg.minecraft.version = j.value("minecraft_version", cfg.minecraft.version);
        cfg.minecraft.protocol_version = j.value("protocol_version", cfg.minecraft.protocol_version);
        cfg.minecraft.connection_mode = j.value("connection_mode", cfg.minecraft.connection_mode);
        cfg.minecraft.knowledge_data_path = j.value("knowledge_data_path", cfg.minecraft.knowledge_data_path);
        if (j.contains("server")) {
            const auto& s = j["server"];
            cfg.minecraft.host = s.value("host", cfg.minecraft.host);
            cfg.minecraft.port = s.value("port", cfg.minecraft.port);
            cfg.minecraft.bridge_port = s.value("bridge_port", cfg.minecraft.bridge_port);
            cfg.minecraft.username = s.value("username", cfg.minecraft.username);
            cfg.minecraft.authorized_test_environment_only = s.value("authorized_test_environment_only", true);
            cfg.minecraft.respect_server_rules = s.value("respect_server_rules", true);
            cfg.minecraft.allow_anticheat_bypass = s.value("allow_anticheat_bypass", false);
        }
    }

    // 4. memory.json
    {
        auto j = readJsonFile(dir / "memory.json");
        if (j.contains("private_memory")) {
            const auto& p = j["private_memory"];
            cfg.memory.private_memory_enabled = p.value("enabled", true);
            cfg.memory.private_db_directory = p.value("db_directory", cfg.memory.private_db_directory);
            cfg.memory.never_export_private_to_global = p.value("never_export_to_global", true);
        }
        if (j.contains("shared_knowledge")) {
            const auto& s = j["shared_knowledge"];
            cfg.memory.shared_sqlite_path = s.value("local_sqlite_path", cfg.memory.shared_sqlite_path);
            cfg.memory.central_postgres_dsn = s.value("central_postgres_dsn", "");
            cfg.memory.cross_installation_sync_available = !cfg.memory.central_postgres_dsn.empty();
            cfg.memory.contribute_approved_knowledge_default = s.value("contribute_approved_knowledge_default", false);
            cfg.memory.require_validation_before_promotion = s.value("require_validation_before_promotion", true);
            cfg.memory.min_confidence_for_retrieval = s.value("min_confidence_for_retrieval", 0.65);
            cfg.memory.strict_pii_rejection = s.value("strict_pii_rejection", true);
            cfg.memory.strict_injection_rejection = s.value("strict_injection_rejection", true);
        }
    }

    // Optional environment overrides for cloud deployments (e.g. Render Environment tab)
    if (const char* env_url = std::getenv("LLM_BASE_URL"); env_url && env_url[0] != '\0') {
        cfg.model.base_url = env_url;
    }
    while (!cfg.model.base_url.empty() && cfg.model.base_url.back() == '/') {
        cfg.model.base_url.pop_back();
    }
    if (const char* env_model = std::getenv("LLM_MODEL_ID"); env_model && env_model[0] != '\0') {
        cfg.model.model_id = env_model;
        cfg.model.chat_mode.model_name = env_model;
        cfg.model.minecraft_mode.model_name = env_model;
        cfg.model.hybrid_mode.model_name = env_model;
    }
    if (const char* env_pg = std::getenv("CENTRAL_POSTGRES_DSN"); env_pg && env_pg[0] != '\0') {
        cfg.memory.central_postgres_dsn = env_pg;
        cfg.memory.cross_installation_sync_available = true;
    }

    validateStrictInvariants(cfg);
    return cfg;
}

void ConfigLoader::validateStrictInvariants(const SystemConfig& cfg) {
    if (!cfg.model.text_only_enforced || cfg.model.allow_vision_inputs || cfg.model.allow_image_generation) {
        throw std::invalid_argument("Product invariant violated: MinecraftLLM must operate strictly in text-only mode with vision and image generation disabled.");
    }
    std::string lower_model = cfg.model.model_id;
    std::transform(lower_model.begin(), lower_model.end(), lower_model.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (lower_model.find("qwen3.5-9b") == std::string::npos) {
        throw std::invalid_argument("Product invariant violated: Primary foundation model must remain Qwen3.5-9B (got: " + cfg.model.model_id + ").");
    }
    if (cfg.minecraft.allow_anticheat_bypass || !cfg.minecraft.respect_server_rules) {
        throw std::invalid_argument("Safety invariant violated: Anti-cheat bypasses are strictly prohibited.");
    }
    if (!cfg.memory.never_export_private_to_global || !cfg.memory.strict_pii_rejection) {
        throw std::invalid_argument("Privacy invariant violated: Private memory must never export to global shared knowledge.");
    }
}

} // namespace mcmind
