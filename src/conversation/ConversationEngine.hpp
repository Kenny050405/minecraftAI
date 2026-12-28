#pragma once

#include "core/Types.hpp"
#include "execution/TaskOrchestrator.hpp"
#include "inference/QwenClient.hpp"
#include "memory/PrivateMemoryStore.hpp"
#include "minecraft/KnowledgeBase.hpp"
#include "shared_knowledge/SharedKnowledgeStore.hpp"

#include <atomic>
#include <string>

namespace mcmind {

struct ConversationTurnResult {
    UserIntent intent = UserIntent::ORDINARY_CHAT;
    InferenceMode mode_used = InferenceMode::CHAT;
    bool interrupted_gameplay = false;
    bool used_live_qwen = false;
    std::string reply;
    std::vector<std::string> retrieved_shared_ids;
};

class ConversationEngine {
public:
    ConversationEngine(const QwenClient& qwen,
                       const KnowledgeBase& kb,
                       SharedKnowledgeStore& shared_store,
                       PrivateMemoryStore& private_store,
                       TaskOrchestrator& orchestrator,
                       bool contribute_global_enabled = false);

    ConversationTurnResult handleMessage(const std::string& user_message);

    void setGlobalContributionEnabled(bool enabled);
    bool isGlobalContributionEnabled() const;

private:
    std::string buildStatusReport() const;
    std::string buildGroundedOfflineReply(UserIntent intent,
                                          const std::string& user_message,
                                          const std::string& kb_context,
                                          const std::vector<SharedKnowledgeEntry>& shared_hits) const;

    const QwenClient& qwen_;
    const KnowledgeBase& kb_;
    SharedKnowledgeStore& shared_store_;
    PrivateMemoryStore& private_store_;
    TaskOrchestrator& orchestrator_;
    std::atomic<bool> contribute_global_enabled_;
};

} // namespace mcmind
