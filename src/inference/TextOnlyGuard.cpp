#include "inference/TextOnlyGuard.hpp"

#include <algorithm>
#include <cctype>
#include <vector>

namespace mcmind {

namespace {
std::string toLower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool containsForbiddenKey(const nlohmann::json& node, std::string& out_violation) {
    static const std::vector<std::string> kForbiddenKeys = {
        "image_url", "video_url", "pixel_values", "pixel_values_videos",
        "image_grid_thw", "video_grid_thw", "mm_processor_kwargs",
        "mmproj", "vision_config", "input_audio", "screenshot"
    };

    if (node.is_object()) {
        for (auto it = node.begin(); it != node.end(); ++it) {
            std::string key = toLower(it.key());
            for (const auto& bad : kForbiddenKeys) {
                if (key == bad) {
                    out_violation = "Forbidden multimodal key detected: '" + it.key() + "'";
                    return true;
                }
            }
            if (containsForbiddenKey(it.value(), out_violation)) {
                return true;
            }
        }
    } else if (node.is_array()) {
        for (const auto& elem : node) {
            if (containsForbiddenKey(elem, out_violation)) {
                return true;
            }
        }
    } else if (node.is_string()) {
        std::string val = toLower(node.get<std::string>());
        if (val.find("data:image/") != std::string::npos ||
            val.find("data:video/") != std::string::npos) {
            out_violation = "Forbidden inline media URI detected in string payload.";
            return true;
        }
    }
    return false;
}
} // namespace

TextOnlyValidationResult TextOnlyGuard::validateRequestPayload(const nlohmann::json& payload) {
    std::string violation;
    if (containsForbiddenKey(payload, violation)) {
        return {false, violation};
    }
    if (payload.contains("messages") && payload["messages"].is_array()) {
        for (const auto& msg : payload["messages"]) {
            if (!msg.is_object() || !msg.contains("content") || !msg["content"].is_string()) {
                return {false, "All chat messages must contain plain UTF-8 string 'content' (multimodal content arrays are rejected)."};
            }
        }
    }
    return {true, ""};
}

TextOnlyValidationResult TextOnlyGuard::validateServeCommand(const std::string& command) {
    std::string lower = toLower(command);
    if (lower.find("--mmproj") != std::string::npos || lower.find("mmproj") != std::string::npos) {
        return {false, "Vision projector (--mmproj) is forbidden in text-only mode."};
    }
    if (lower.find("vllm serve") != std::string::npos &&
        lower.find("--language-model-only") == std::string::npos) {
        return {false, "vLLM serving Qwen3.5-9B must include --language-model-only to disable the vision encoder."};
    }
    return {true, ""};
}

} // namespace mcmind
