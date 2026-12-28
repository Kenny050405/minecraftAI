#include "conversation/IntentClassifier.hpp"

#include <algorithm>
#include <cctype>
#include <vector>

namespace mcmind {

namespace {
std::string toLowerCopy(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool containsAny(const std::string& s, const std::vector<std::string>& needles) {
    for (const auto& n : needles) {
        if (s.find(n) != std::string::npos) return true;
    }
    return false;
}
} // namespace

UserIntent IntentClassifier::classify(const std::string& user_message) {
    std::string lower = toLowerCopy(user_message);

    // 1. Urgent stop / pause / cancel
    if (containsAny(lower, {"stop immediately", "stop playing", "stop!", "pause", "cancel task", "cancel objective", "halt"}) ||
        lower == "stop") {
        return UserIntent::PAUSE_STOP;
    }

    // 2. Resume
    if (lower == "resume" || containsAny(lower, {"resume playing", "resume task", "continue playing"})) {
        return UserIntent::RESUME;
    }

    // 3. Global shared knowledge contribution / correction
    if (containsAny(lower, {"share this tip globally", "contribute globally", "contribute knowledge",
                            "add to global", "global database", "more efficient method", "better strategy:"})) {
        return UserIntent::CONTRIBUTE_GLOBAL;
    }

    // 4. Private memory request
    if (containsAny(lower, {"remember that i", "remember my", "save my preference", "for my private"})) {
        return UserIntent::REMEMBER_PRIVATE;
    }

    // 5. Gameplay status / why-are-you-doing inquiry (read-only, never interrupts!)
    if (containsAny(lower, {"what are you doing", "why are you mining", "why are you", "current status",
                            "current objective", "task progress", "where are you", "how is the base"})) {
        return UserIntent::STATUS_QUERY;
    }

    // 6. Modify / switch existing objective
    if (containsAny(lower, {"instead", "switch objective", "change objective", "cancel that and", "do this instead"})) {
        return UserIntent::MODIFY_OBJECTIVE;
    }

    // 7. Educational / explanatory Minecraft question (MUST NOT trigger gameplay!)
    bool is_question = (lower.find('?') != std::string::npos) ||
                       containsAny(lower, {"explain ", "how do ", "how does ", "how many ", "what is ", "what are ", "tell me about ", "can you explain"});
    bool mentions_mc = containsAny(lower, {
        "minecraft", "villager", "enchant", "redstone", "creeper", "iron armor", "iron_ore",
        "diamond", "nether", "furnace", "crafting", "pickaxe", "biome", "farmland", "farm",
        "mob", "smelt", "torch", "obsidian", "starter base", "village"
    });

    if (is_question && mentions_mc) {
        return UserIntent::MINECRAFT_QUESTION;
    }

    // 8. Imperative gameplay objectives
    if (!is_question && containsAny(lower, {
        "get iron armor", "get full iron armor", "build a starter base", "build starter base",
        "start a survival", "find a village", "gather ", "collect ", "mine ", "craft ",
        "build a ", "return to base", "explore this", "organize my inventory"
    })) {
        return UserIntent::NEW_OBJECTIVE;
    }

    if (mentions_mc) {
        return UserIntent::MINECRAFT_QUESTION;
    }
    return UserIntent::ORDINARY_CHAT;
}

} // namespace mcmind
