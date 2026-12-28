#pragma once

#include <string>
#include <vector>

namespace mcmind {

struct PrivacyCheckResult {
    bool safe = true;
    std::vector<std::string> violations;
};

class PrivacyFilter {
public:
    // Strictly inspects text for PII, credentials, IP/private server addresses,
    // real names/handles, contact info, or raw chat transcripts.
    static PrivacyCheckResult inspect(const std::string& text);
};

} // namespace mcmind
