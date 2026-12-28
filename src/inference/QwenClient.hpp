#pragma once

#include "core/Config.hpp"
#include "core/Types.hpp"

#include <string>
#include <vector>
#include <nlohmann/json.hpp>

namespace mcmind {

struct ChatMessage {
    std::string role;    // "system", "user", "assistant"
    std::string content; // strictly text-only
};

struct InferenceResponse {
    bool ok = false;
    bool server_reachable = false;
    InferenceMode mode_used = InferenceMode::CHAT;
    std::string model_used;
    std::string content;
    std::string reasoning_trace; // parsed from <think>...</think> or reasoning_content
    std::string error;
    int64_t latency_ms = 0;
};

struct ServerHealth {
    bool reachable = false;
    std::string endpoint;
    std::vector<std::string> available_models;
    std::string error;
};

class QwenClient {
public:
    explicit QwenClient(ModelConfig config);

    // Builds an OpenAI-compatible text-only chat completion payload with official Qwen3.5 parameters.
    nlohmann::json buildPayload(const std::vector<ChatMessage>& messages,
                                InferenceMode mode,
                                std::optional<bool> override_thinking = std::nullopt) const;

    // Sends request over HTTP(S) via libcurl to vLLM (--language-model-only) / SGLang / llama.cpp.
    InferenceResponse chatCompletion(const std::vector<ChatMessage>& messages,
                                     InferenceMode mode,
                                     const CancellationToken& cancel = CancellationToken{},
                                     std::optional<bool> override_thinking = std::nullopt) const;

    // Checks GET /models on the configured inference server.
    ServerHealth probeServer() const;

    // Utility to split Qwen3.5 <think>...</think> tags cleanly.
    static std::pair<std::string, std::string> splitThinkBlock(const std::string& raw);

    const ModelConfig& config() const { return config_; }

private:
    const SamplingPreset& presetForMode(InferenceMode mode) const;
    ModelConfig config_;
};

} // namespace mcmind
