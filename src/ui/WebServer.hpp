#pragma once

#include "conversation/ConversationEngine.hpp"
#include "execution/TaskOrchestrator.hpp"
#include "inference/QwenClient.hpp"
#include "shared_knowledge/SharedKnowledgeStore.hpp"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace mcmind {

class WebServer {
public:
    WebServer(TaskOrchestrator& orchestrator,
              QwenClient& qwen,
              SharedKnowledgeStore& shared_store,
              ConversationEngine& conv);
    ~WebServer();

    // Binds 0.0.0.0:port (pass 0 to let OS pick an ephemeral port for testing).
    bool start(uint16_t port);
    void stop();
    void wait();

    bool isRunning() const { return running_.load(); }
    uint16_t boundPort() const { return bound_port_.load(); }

private:
    void acceptLoop();
    void handleClient(int client_fd);
    std::string buildStatusJson() const;
    std::string handleChatApi(const std::string& body);
    static std::string buildHttpResponse(int status_code,
                                         const std::string& status_text,
                                         const std::string& content_type,
                                         const std::string& body);
    static std::string indexHtml();

    TaskOrchestrator& orchestrator_;
    QwenClient& qwen_;
    SharedKnowledgeStore& shared_store_;
    ConversationEngine& conv_;

    std::atomic<bool> running_{false};
    std::atomic<uint16_t> bound_port_{0};
    int listen_fd_ = -1;
    std::thread accept_thread_;
    mutable std::mutex api_mutex_;
};

} // namespace mcmind
