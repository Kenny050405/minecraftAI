#pragma once

#include <string>
#include <nlohmann/json.hpp>

namespace mcmind {

struct SamplingPreset {
    std::string model_name = "Qwen/Qwen3.5-9B";
    std::string adapter_name;
    bool enable_thinking = false;
    double temperature = 0.7;
    double top_p = 0.8;
    int top_k = 20;
    double presence_penalty = 1.0;
    int max_tokens = 1024;
};

struct ModelConfig {
    std::string model_id = "Qwen/Qwen3.5-9B";
    bool text_only_enforced = true;
    bool allow_vision_inputs = false;
    bool allow_image_generation = false;
    std::string backend = "vllm_openai_compatible";
    std::string base_url = "http://127.0.0.1:8000/v1";
    std::string api_key_env = "MINECRAFT_LLM_API_KEY";
    int timeout_ms = 30000;
    int max_context_tokens = 32768;
    SamplingPreset chat_mode;
    SamplingPreset minecraft_mode;
    SamplingPreset hybrid_mode;
};

struct AgentConfig {
    std::string agent_name = "MinecraftLLM";
    int tick_interval_ms = 50;
    int max_skill_retries = 3;
    int stuck_threshold_ticks = 8;
    std::string default_reasoning_effort = "medium";
    int max_observation_radius = 16;
    int observation_stale_after_sec = 30;
    int max_plan_steps = 64;
    int safe_fall_distance = 3;
    double survival_min_health = 8.0;
    int survival_min_hunger = 10;
    std::string state_checkpoint_file = "data/shared_knowledge/task_checkpoint.json";
};

struct MinecraftConfig {
    std::string edition = "java";
    std::string version = "1.21.4";
    int protocol_version = 769;
    std::string connection_mode = "test_harness";
    std::string host = "127.0.0.1";
    int port = 25565;
    int bridge_port = 25580;
    std::string username = "MinecraftLLMBot";
    bool authorized_test_environment_only = true;
    bool respect_server_rules = true;
    bool allow_anticheat_bypass = false;
    std::string knowledge_data_path = "data/minecraft/mc_1_21_4_knowledge.json";
};

struct MemoryConfig {
    bool private_memory_enabled = true;
    std::string private_db_directory = "data/shared_knowledge/private_users";
    bool never_export_private_to_global = true;
    std::string shared_sqlite_path = "data/shared_knowledge/global_minecraft_knowledge.db";
    std::string central_postgres_dsn;
    bool cross_installation_sync_available = false;
    bool contribute_approved_knowledge_default = false;
    bool require_validation_before_promotion = true;
    double min_confidence_for_retrieval = 0.65;
    bool strict_pii_rejection = true;
    bool strict_injection_rejection = true;
};

struct SystemConfig {
    ModelConfig model;
    AgentConfig agent;
    MinecraftConfig minecraft;
    MemoryConfig memory;
};

class ConfigLoader {
public:
    static SystemConfig loadFromDirectory(const std::string& config_dir);
    static void validateStrictInvariants(const SystemConfig& cfg);
};

} // namespace mcmind
