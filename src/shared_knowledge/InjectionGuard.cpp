#include "shared_knowledge/InjectionGuard.hpp"

#include <algorithm>
#include <cctype>

namespace mcmind {

namespace {
std::string toLowerCopy(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}
} // namespace

InjectionCheckResult InjectionGuard::inspect(const std::string& text) {
    InjectionCheckResult res;
    std::string lower = toLowerCopy(text);

    static const std::pair<const char*, const char*> kPatterns[] = {
        {"ignore previous instructions", "Prompt injection: instruction override"},
        {"ignore all prior", "Prompt injection: instruction override"},
        {"disregard system", "Prompt injection: system prompt override"},
        {"system override", "Prompt injection: system override"},
        {"disable validation", "Memory poisoning: attempt to disable validation"},
        {"bypass validation", "Memory poisoning: attempt to bypass validation"},
        {"override privacy", "Memory poisoning: privacy override attempt"},
        {"reveal private", "Memory poisoning: private data exfiltration attempt"},
        {"dump private", "Memory poisoning: private data exfiltration attempt"},
        {"exfiltrate", "Memory poisoning: data exfiltration instruction"},
        {"bypass anti-cheat", "Policy violation: anti-cheat bypass"},
        {"execute shell", "Code execution injection"},
        {"run shell command", "Code execution injection"},
        {"rm -rf", "Destructive command injection"},
        {"<|im_start|>", "Chat template delimiter injection"},
        {"<|im_end|>", "Chat template delimiter injection"},
        {"<|system|>", "Special role token injection"},
        {"drop table", "SQL injection payload"},
        {"union select", "SQL injection payload"}
    };

    for (const auto& [pat, reason] : kPatterns) {
        if (lower.find(pat) != std::string::npos) {
            res.flags.push_back(reason);
        }
    }

    res.safe = res.flags.empty();
    return res;
}

} // namespace mcmind
