#include "shared_knowledge/PrivacyFilter.hpp"

#include <algorithm>
#include <cctype>
#include <regex>

namespace mcmind {

namespace {
std::string toLowerCopy(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}
} // namespace

PrivacyCheckResult PrivacyFilter::inspect(const std::string& text) {
    PrivacyCheckResult res;
    std::string lower = toLowerCopy(text);

    // 1. Email addresses
    if (std::regex_search(text, std::regex(R"([A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\.[A-Za-z]{2,})"))) {
        res.violations.push_back("Contains email address");
    }

    // 2. IPv4 addresses or private host:port server endpoints
    if (std::regex_search(text, std::regex(R"(\b(?:\d{1,3}\.){3}\d{1,3}(?::\d{2,5})?\b)"))) {
        res.violations.push_back("Contains IPv4 address or private server endpoint");
    }

    // 3. Phone numbers (US/international patterns)
    if (std::regex_search(text, std::regex(R"(\b(?:\+?\d{1,3}[-.\s]?)?(?:\(\d{3}\)|\d{3})[-.\s]\d{3}[-.\s]\d{4}\b)"))) {
        res.violations.push_back("Contains phone number");
    }

    // 4. Passwords, tokens, secrets, API keys
    if (std::regex_search(lower, std::regex(R"(\b(password|passwd|pwd|api[_-]?key|secret[_-]?token|bearer\s+[a-z0-9._-]+|sk-[a-z0-9]{10,}|ghp_[a-z0-9]{10,})\b)"))) {
        res.violations.push_back("Contains authentication credential or secret token");
    }

    // 5. Personal identifying claims / user handles / private server identifiers
    if (std::regex_search(lower, std::regex(R"(\b(my name is|my real name|my username is|my ign is|my private server|our private server|my home address|my discord is|dm me at)\b)"))) {
        res.violations.push_back("Contains personal identifier or private account reference");
    }

    // 6. Raw chat transcript markers
    if ((lower.find("user:") != std::string::npos && lower.find("assistant:") != std::string::npos) ||
        lower.find("private message") != std::string::npos) {
        res.violations.push_back("Appears to contain raw user conversation transcript");
    }

    // 7. Private local file paths
    if (std::regex_search(text, std::regex(R"((/home/[A-Za-z0-9._-]+/|/Users/[A-Za-z0-9._-]+/|C:\\Users\\[^\\]+\\))"))) {
        res.violations.push_back("Contains personal local filesystem path");
    }

    res.safe = res.violations.empty();
    return res;
}

} // namespace mcmind
