#include "skills/ActionSchema.hpp"

#include <algorithm>
#include <cctype>
#include <unordered_set>

namespace mcmind {

namespace {
bool hasSuspiciousCodePayload(const std::string& s) {
    std::string lower = s;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    static const char* kForbidden[] = {
        "system(", "popen(", "exec(", "rm -rf", "bash -c", "/bin/sh",
        "$(", "`", "&&", "||", ";", "#include", "int main"
    };
    for (const char* pat : kForbidden) {
        if (lower.find(pat) != std::string::npos) return true;
    }
    return false;
}

bool validateNoCodeInJson(const nlohmann::json& j) {
    if (j.is_string()) {
        return !hasSuspiciousCodePayload(j.get<std::string>());
    }
    if (j.is_object()) {
        for (auto it = j.begin(); it != j.end(); ++it) {
            if (!validateNoCodeInJson(it.value())) return false;
        }
    } else if (j.is_array()) {
        for (const auto& el : j) {
            if (!validateNoCodeInJson(el)) return false;
        }
    }
    return true;
}

bool isValidIdentifier(const std::string& s) {
    if (s.empty() || s.size() > 64) return false;
    for (unsigned char c : s) {
        if (!(std::isalnum(c) || c == '_' || c == ':')) return false;
    }
    return true;
}
} // namespace

ActionValidationResult ActionSchema::validate(const SkillProposal& proposal) {
    static const std::unordered_set<std::string> kAllowedSkills = {
        "MoveTo", "ExploreArea", "InspectInventory", "InspectBlock",
        "CollectResource", "MineBlock", "CraftItem", "EquipItem",
        "PlaceBlock", "BuildBlueprint", "DepositItems", "SmeltItem",
        "SurviveCheck", "ReturnToBase", "VerifyObjective"
    };

    if (!kAllowedSkills.contains(proposal.skill)) {
        return {false, "Rejected unapproved or unknown skill: '" + proposal.skill + "'"};
    }
    if (!proposal.args.is_object()) {
        return {false, "Skill 'args' must be a JSON object."};
    }
    if (!validateNoCodeInJson(proposal.args)) {
        return {false, "Rejected skill args containing forbidden shell/code tokens."};
    }

    const auto& a = proposal.args;
    auto requireInt = [&](const std::string& key) -> bool {
        return a.contains(key) && a[key].is_number_integer();
    };
    auto requireId = [&](const std::string& key) -> bool {
        return a.contains(key) && a[key].is_string() && isValidIdentifier(a[key].get<std::string>());
    };

    if (proposal.skill == "MoveTo" || proposal.skill == "MineBlock" || proposal.skill == "InspectBlock") {
        if (!requireInt("x") || !requireInt("y") || !requireInt("z")) {
            return {false, proposal.skill + " requires integer x, y, z coordinates."};
        }
        int y = a["y"].get<int>();
        if (y < -64 || y > 320) {
            return {false, "Coordinate y out of valid Minecraft world bounds [-64, 320]."};
        }
    } else if (proposal.skill == "PlaceBlock") {
        if (!requireInt("x") || !requireInt("y") || !requireInt("z") || !requireId("block")) {
            return {false, "PlaceBlock requires integer x, y, z and valid block identifier."};
        }
    } else if (proposal.skill == "CraftItem" || proposal.skill == "SmeltItem" || proposal.skill == "CollectResource") {
        if (!requireId("item") || !requireInt("count") || a["count"].get<int>() <= 0 || a["count"].get<int>() > 256) {
            return {false, proposal.skill + " requires valid 'item' identifier and 'count' in [1, 256]."};
        }
    } else if (proposal.skill == "EquipItem") {
        if (!requireId("item")) {
            return {false, "EquipItem requires valid 'item' identifier."};
        }
    } else if (proposal.skill == "BuildBlueprint") {
        if (!requireId("blueprint") || !requireInt("origin_x") || !requireInt("origin_y") || !requireInt("origin_z")) {
            return {false, "BuildBlueprint requires valid 'blueprint' and integer origin_x/y/z."};
        }
    } else if (proposal.skill == "DepositItems") {
        if (!requireInt("x") || !requireInt("y") || !requireInt("z") || !requireId("item") || !requireInt("count")) {
            return {false, "DepositItems requires chest x, y, z, valid item, and count."};
        }
    }

    return {true, ""};
}

std::optional<SkillProposal> ActionSchema::parseAndValidateJson(const std::string& json_text, std::string& out_error) {
    try {
        auto j = nlohmann::json::parse(json_text);
        if (!j.is_object() || !j.contains("skill") || !j["skill"].is_string()) {
            out_error = "Action JSON must be an object containing string 'skill'.";
            return std::nullopt;
        }
        SkillProposal p;
        p.skill = j["skill"].get<std::string>();
        p.args = j.contains("args") ? j["args"] : nlohmann::json::object();
        p.reason = j.value("reason", "");
        auto vr = validate(p);
        if (!vr.valid) {
            out_error = vr.error;
            return std::nullopt;
        }
        return p;
    } catch (const std::exception& e) {
        out_error = std::string("Malformed action JSON: ") + e.what();
        return std::nullopt;
    }
}

} // namespace mcmind
