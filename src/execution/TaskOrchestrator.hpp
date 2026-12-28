#pragma once

#include "core/Config.hpp"
#include "core/Types.hpp"
#include "minecraft/KnowledgeBase.hpp"
#include "networking/IMinecraftConnection.hpp"
#include "perception/WorldPerception.hpp"
#include "planning/TaskPlanner.hpp"
#include "skills/SkillEngine.hpp"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace mcmind {

enum class OrchestratorState {
    IDLE,
    RUNNING,
    PAUSED,
    COMPLETED,
    FAILED,
    CANCELLED
};

inline std::string toString(OrchestratorState s) {
    switch (s) {
        case OrchestratorState::IDLE: return "IDLE";
        case OrchestratorState::RUNNING: return "RUNNING";
        case OrchestratorState::PAUSED: return "PAUSED";
        case OrchestratorState::COMPLETED: return "COMPLETED";
        case OrchestratorState::FAILED: return "FAILED";
        case OrchestratorState::CANCELLED: return "CANCELLED";
    }
    return "IDLE";
}

struct GameplayStatusSnapshot {
    OrchestratorState state = OrchestratorState::IDLE;
    bool connected = false;
    bool live_minecraft_server = false;
    std::string backend_name;
    std::string objective;
    std::string current_step_description;
    std::string current_skill;
    std::size_t completed_steps = 0;
    std::size_t total_steps = 0;
    std::string last_error;
    PlayerState player;
    std::vector<std::string> recent_events;
};

class TaskOrchestrator {
public:
    TaskOrchestrator(IMinecraftConnection& conn,
                     WorldPerception& perception,
                     const KnowledgeBase& kb,
                     AgentConfig cfg);
    ~TaskOrchestrator();

    TaskOrchestrator(const TaskOrchestrator&) = delete;
    TaskOrchestrator& operator=(const TaskOrchestrator&) = delete;

    // Configures artificial inter-step pacing (ms) for interactive/concurrency testing.
    void setStepPacingMs(int ms);

    bool startObjective(const std::string& objective_text);
    bool replaceObjective(const std::string& new_objective_text);
    bool resumeFromCheckpoint(const std::string& checkpoint_path);

    void pause();
    void resume();
    void stopAndCancel();

    bool waitUntilFinished(int timeout_ms = 10000);

    GameplayStatusSnapshot statusSnapshot() const;
    std::optional<ObjectivePlan> currentPlanCopy() const;

private:
    void workerLoop(ObjectivePlan plan, CancellationToken token);
    void pushEventUnlocked(const std::string& evt);

    IMinecraftConnection& conn_;
    WorldPerception& perception_;
    const KnowledgeBase& kb_;
    AgentConfig cfg_;
    TaskPlanner planner_;
    SkillEngine skill_engine_;

    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::condition_variable done_cv_;

    OrchestratorState state_ = OrchestratorState::IDLE;
    std::optional<ObjectivePlan> active_plan_;
    std::string current_step_desc_;
    std::string current_skill_;
    std::string last_error_;
    std::deque<std::string> events_;
    bool pause_requested_ = false;
    std::atomic<int> step_pacing_ms_{0};
    CancellationToken current_token_;
    std::thread worker_;
};

} // namespace mcmind
