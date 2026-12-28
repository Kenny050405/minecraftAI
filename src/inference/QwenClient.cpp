#include "inference/QwenClient.hpp"
#include "inference/TextOnlyGuard.hpp"
#include "core/Logger.hpp"

#include <cstdlib>
#include <curl/curl.h>
#include <sstream>

namespace mcmind {

namespace {
std::size_t curlWriteCallback(void* contents, std::size_t size, std::size_t nmemb, void* userp) {
    std::size_t total = size * nmemb;
    auto* buffer = static_cast<std::string*>(userp);
    buffer->append(static_cast<char*>(contents), total);
    return total;
}

int curlProgressCallback(void* clientp, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    const auto* token = static_cast<const CancellationToken*>(clientp);
    if (token && token->isCancelled()) {
        return 1; // abort transfer cleanly
    }
    return 0;
}

std::string trimWhitespace(const std::string& s) {
    std::size_t start = s.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) return "";
    std::size_t end = s.find_last_not_of(" \t\r\n");
    return s.substr(start, end - start + 1);
}
} // namespace

QwenClient::QwenClient(ModelConfig config) : config_(std::move(config)) {
    static bool curl_initialized = []() {
        curl_global_init(CURL_GLOBAL_DEFAULT);
        return true;
    }();
    (void)curl_initialized;
}

const SamplingPreset& QwenClient::presetForMode(InferenceMode mode) const {
    switch (mode) {
        case InferenceMode::CHAT:      return config_.chat_mode;
        case InferenceMode::MINECRAFT: return config_.minecraft_mode;
        case InferenceMode::HYBRID:    return config_.hybrid_mode;
    }
    return config_.chat_mode;
}

nlohmann::json QwenClient::buildPayload(const std::vector<ChatMessage>& messages,
                                        InferenceMode mode,
                                        std::optional<bool> override_thinking) const {
    const auto& preset = presetForMode(mode);
    bool thinking = override_thinking.value_or(preset.enable_thinking);

    nlohmann::json msg_array = nlohmann::json::array();
    for (const auto& m : messages) {
        msg_array.push_back({
            {"role", m.role},
            {"content", m.content}
        });
    }

    // Use verified official Qwen3.5 sampling and chat_template_kwargs parameters.
    std::string target_model = preset.model_name.empty() ? config_.model_id : preset.model_name;
    nlohmann::json payload = {
        {"model", target_model},
        {"messages", msg_array},
        {"max_tokens", preset.max_tokens},
        {"temperature", preset.temperature},
        {"top_p", preset.top_p},
        {"top_k", preset.top_k},
        {"presence_penalty", preset.presence_penalty},
        {"chat_template_kwargs", {{"enable_thinking", thinking}}}
    };
    return payload;
}

std::pair<std::string, std::string> QwenClient::splitThinkBlock(const std::string& raw) {
    const std::string open_tag = "<think>";
    const std::string close_tag = "</think>";
    auto start = raw.find(open_tag);
    auto end = raw.find(close_tag);
    if (start != std::string::npos && end != std::string::npos && end > start) {
        std::string think = trimWhitespace(raw.substr(start + open_tag.size(), end - (start + open_tag.size())));
        std::string rest = trimWhitespace(raw.substr(end + close_tag.size()));
        return {think, rest};
    }
    return {"", trimWhitespace(raw)};
}

ServerHealth QwenClient::probeServer() const {
    ServerHealth health;
    health.endpoint = config_.base_url + "/models";

    CURL* curl = curl_easy_init();
    if (!curl) {
        health.error = "Failed to initialize libcurl";
        return health;
    }

    std::string response_body;
    curl_easy_setopt(curl, CURLOPT_URL, health.endpoint.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curlWriteCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response_body);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 1500L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 2500L);

    CURLcode res = curl_easy_perform(curl);
    long http_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
    curl_easy_cleanup(curl);

    if (res != CURLE_OK) {
        health.reachable = false;
        health.error = curl_easy_strerror(res);
        return health;
    }

    if (http_code >= 200 && http_code < 300) {
        health.reachable = true;
        try {
            auto j = nlohmann::json::parse(response_body);
            if (j.contains("data") && j["data"].is_array()) {
                for (const auto& item : j["data"]) {
                    if (item.contains("id") && item["id"].is_string()) {
                        health.available_models.push_back(item["id"].get<std::string>());
                    }
                }
            }
        } catch (const std::exception& e) {
            health.error = std::string("Model list parse warning: ") + e.what();
        }
    } else {
        health.reachable = false;
        health.error = "HTTP " + std::to_string(http_code);
    }
    return health;
}

InferenceResponse QwenClient::chatCompletion(const std::vector<ChatMessage>& messages,
                                             InferenceMode mode,
                                             const CancellationToken& cancel,
                                             std::optional<bool> override_thinking) const {
    InferenceResponse resp;
    resp.mode_used = mode;
    int64_t t0 = nowEpochMs();

    auto payload = buildPayload(messages, mode, override_thinking);
    resp.model_used = payload.value("model", config_.model_id);

    // Hard text-only guard check before any bytes leave process.
    auto guard = TextOnlyGuard::validateRequestPayload(payload);
    if (!guard.valid) {
        resp.ok = false;
        resp.error = "TextOnlyGuard blocked request: " + guard.violation_reason;
        Logger::instance().error("QwenClient", resp.error);
        return resp;
    }

    if (cancel.isCancelled()) {
        resp.ok = false;
        resp.error = "Inference cancelled before dispatch.";
        return resp;
    }

    CURL* curl = curl_easy_init();
    if (!curl) {
        resp.ok = false;
        resp.error = "Failed to initialize libcurl.";
        return resp;
    }

    std::string url = config_.base_url + "/chat/completions";
    auto runPost = [&](const nlohmann::json& req_json, std::string& out_body, long& out_http) -> CURLcode {
        out_body.clear();
        out_http = 0;
        CURL* handle = curl_easy_init();
        if (!handle) return CURLE_FAILED_INIT;

        std::string body_str = req_json.dump();
        struct curl_slist* headers = nullptr;
        headers = curl_slist_append(headers, "Content-Type: application/json");
        const char* env_key = std::getenv(config_.api_key_env.c_str());
        std::string auth_header = std::string("Authorization: Bearer ") + (env_key && env_key[0] != '\0' ? env_key : "EMPTY");
        headers = curl_slist_append(headers, auth_header.c_str());
        if (config_.base_url.find("openrouter.ai") != std::string::npos) {
            headers = curl_slist_append(headers, "X-Title: MinecraftLLM");
        }

        curl_easy_setopt(handle, CURLOPT_URL, url.c_str());
        curl_easy_setopt(handle, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(handle, CURLOPT_POSTFIELDS, body_str.c_str());
        curl_easy_setopt(handle, CURLOPT_POSTFIELDSIZE, static_cast<long>(body_str.size()));
        curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, curlWriteCallback);
        curl_easy_setopt(handle, CURLOPT_WRITEDATA, &out_body);
        curl_easy_setopt(handle, CURLOPT_CONNECTTIMEOUT_MS, 8000L);
        curl_easy_setopt(handle, CURLOPT_TIMEOUT_MS, static_cast<long>(config_.timeout_ms));
        curl_easy_setopt(handle, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(handle, CURLOPT_XFERINFOFUNCTION, curlProgressCallback);
        curl_easy_setopt(handle, CURLOPT_XFERINFODATA, const_cast<CancellationToken*>(&cancel));

        CURLcode rc = curl_easy_perform(handle);
        curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &out_http);
        curl_slist_free_all(headers);
        curl_easy_cleanup(handle);
        return rc;
    };

    curl_easy_cleanup(curl); // handle managed inside runPost
    std::string response_body;
    long http_code = 0;
    CURLcode res = runPost(payload, response_body, http_code);

    // Some hosted OpenAI-compatible gateways (e.g. OpenRouter / HF Inference Providers) reject vLLM-only fields.
    if (res == CURLE_OK && (http_code == 400 || http_code == 422) &&
        (payload.contains("chat_template_kwargs") || payload.contains("top_k"))) {
        nlohmann::json compat_payload = payload;
        compat_payload.erase("chat_template_kwargs");
        compat_payload.erase("top_k");
        if (TextOnlyGuard::validateRequestPayload(compat_payload).valid) {
            res = runPost(compat_payload, response_body, http_code);
        }
    }

    resp.latency_ms = nowEpochMs() - t0;

    if (res == CURLE_ABORTED_BY_CALLBACK) {
        resp.ok = false;
        resp.error = "Inference aborted via CancellationToken.";
        return resp;
    }
    if (res != CURLE_OK) {
        resp.ok = false;
        resp.server_reachable = false;
        resp.error = std::string("Inference backend unreachable (") + curl_easy_strerror(res) + ")";
        return resp;
    }

    resp.server_reachable = true;
    if (http_code < 200 || http_code >= 300) {
        resp.ok = false;
        resp.error = "Inference server returned HTTP " + std::to_string(http_code) + ": " + response_body.substr(0, 300);
        return resp;
    }

    try {
        auto parsed = nlohmann::json::parse(response_body);
        if (!parsed.contains("choices") || !parsed["choices"].is_array() || parsed["choices"].empty()) {
            resp.ok = false;
            resp.error = "Malformed inference response: missing choices array.";
            return resp;
        }
        const auto& msg = parsed["choices"][0]["message"];
        std::string content = msg.contains("content") && msg["content"].is_string()
                                  ? msg["content"].get<std::string>()
                                  : "";
        std::string reasoning = msg.contains("reasoning_content") && msg["reasoning_content"].is_string()
                                    ? msg["reasoning_content"].get<std::string>()
                                    : "";
        auto [inline_think, clean_content] = splitThinkBlock(content);
        if (reasoning.empty() && !inline_think.empty()) {
            reasoning = inline_think;
        }
        resp.reasoning_trace = reasoning;
        resp.content = clean_content;
        resp.ok = true;
    } catch (const std::exception& e) {
        resp.ok = false;
        resp.error = std::string("Failed to parse inference JSON: ") + e.what();
    }
    return resp;
}

} // namespace mcmind
