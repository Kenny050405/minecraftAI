#pragma once

#include <string>
#include <vector>

namespace mcmind {

struct InjectionCheckResult {
    bool safe = true;
    std::vector<std::string> flags;
};

class InjectionGuard {
public:
    // Blocks memory poisoning, prompt injection, privacy bypasses,
    // arbitrary code execution, and rule-bypass payloads.
    static InjectionCheckResult inspect(const std::string& text);
};

} // namespace mcmind
