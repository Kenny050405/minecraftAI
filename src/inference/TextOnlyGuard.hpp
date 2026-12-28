#pragma once

#include <string>
#include <nlohmann/json.hpp>

namespace mcmind {

struct TextOnlyValidationResult {
    bool valid = true;
    std::string violation_reason;
};

class TextOnlyGuard {
public:
    // Rejects any multimodal keys (image_url, video_url, pixel_values, mmproj,
    // image_grid_thw, audio, base64 data:image URIs, non-string message content).
    static TextOnlyValidationResult validateRequestPayload(const nlohmann::json& payload);

    // Validates that a CLI serve command does not load a vision projector or enable image inputs.
    static TextOnlyValidationResult validateServeCommand(const std::string& command);
};

} // namespace mcmind
