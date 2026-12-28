#pragma once

#include "core/Types.hpp"

#include <string>

namespace mcmind {

struct ActionValidationResult {
    bool valid = false;
    std::string error;
};

class ActionSchema {
public:
    static ActionValidationResult validate(const SkillProposal& proposal);
    static std::optional<SkillProposal> parseAndValidateJson(const std::string& json_text, std::string& out_error);
};

} // namespace mcmind
