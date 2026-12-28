#include "execution/TaskOrchestrator.hpp"
#include "core/Logger.hpp"

#include <chrono>

namespace mcmind {

TaskOrchestrator::TaskOrchestrator(IMinecraftConnection& conn,
                                   WorldPerception& perception,
                                   const KnowledgeBase& kb,
                                   AgentConfig cfg)
    : conn_(conn),
      perception_(perception),
      kb_(kb),
      cfg_(std::move(cfg)),
      planner_(kb),
      skill_engine_(conn, perception, kb, cfg_) {}

TaskOrchestrator::~TaskOrchestrator() {
    stopAndCancel();
}

void TaskOrchestrator::setStepPacingMs(int ms) {
    step_pacing_ms_.store(std::max(0, ms), std::memory_order_relaxed);
}

void TaskOrchestrator::pushEventUnlocked(const std::string& evt) {
    events_.push_back(evt);
    if (events_.size() > 30) events_.pop_front();
}

bool TaskOrchestrator::startObjective(const std::string& objective_text) {
    stopAndCancel();
    if (!conn_.isConnected()) {
        std::lock_guard<std::mutex> lock(mutex_);
        last_error_ = "Cannot start objective: Minecraft backend is disconnected.";
        state_ = OrchestratorState::FAILED;
        return false;
    }

    perception_.refresh(conn_, cfg_.max_observation_radius);
    ObjectivePlan plan = planner_.buildPlan(objective_text, perception_);

    CancellationToken token;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        current_token_ = token;
        pause_requested_ = false;
        active_plan_ = plan;
        state_ = OrchestratorState::RUNNING;
        last_error_.clear();
        pushEventUnlocked("Started objective: " + objective_text + " (" + std::to_string(plan.steps.size()) + " steps)");
    }

    worker_ = std::thread(&TaskOrchestrator::workerLoop, this, std::move(plan), token);
    return true;
}

bool TaskOrchestrator::replaceObjective(const std::string& new_objective_text) {
    Logger::instance().info("TaskOrchestrator", "Replacing objective with: " + new_objective_text);
    return startObjective(new_objective_text);
}

bool TaskOrchestrator::resumeFromCheckpoint(const std::string& checkpoint_path) {
    stopAndCancel();
    if (!conn_.isConnected()) return false;

    auto saved = TaskPlanner::loadCheckpoint(checkpoint_path);
    if (!saved) return false;

    // Rule 13: Mark prior world cache HISTORICAL and re-observe actual world before continuing!
    perception_.markAllHistorical();
    perception_.refresh(conn_, cfg_.max_observation_radius);

    // Re-evaluate plan against actual post-restart world & inventory state
    ObjectivePlan adapted_plan = planner_.buildPlan(saved->objective_text, perception_);

    CancellationToken token;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        current_token_ = token;
        pause_requested_ = false;
        active_plan_ = adapted_plan;
        state_ = OrchestratorState::RUNNING;
        last_error_.clear();
        pushEventUnlocked("Recovered objective from checkpoint after re-observing live world: " + adapted_plan.objective_text);
    }

    worker_ = std::thread(&TaskOrchestrator::workerLoop, this, std::move(adapted_plan), token);
    return true;
}

void TaskOrchestrator::pause() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_ == OrchestratorState::RUNNING) {
        pause_requested_ = true;
        state_ = OrchestratorState::PAUSED;
        pushEventUnlocked("Gameplay paused by user.");
    }
}

void TaskOrchestrator::resume() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (state_ == OrchestratorState::PAUSED) {
            pause_requested_ = false;
            state_ = OrchestratorState::RUNNING;
            pushEventUnlocked("Gameplay resumed by user.");
        }
    }
    cv_.notify_all();
}

void TaskOrchestrator::stopAndCancel() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        current_token_.cancel();
        pause_requested_ = false;
        if (state_ == OrchestratorState::RUNNING || state_ == OrchestratorState::PAUSED) {
            state_ = OrchestratorState::CANCELLED;
            pushEventUnlocked("Active task cancelled immediately.");
        }
    }
    cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
}

bool TaskOrchestrator::waitUntilFinished(int timeout_ms) {
    std::unique_lock<std::mutex> lock(mutex_);
    return done_cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms), [&]() {
        return state_ != OrchestratorState::RUNNING && state_ != OrchestratorState::PAUSED;
    });
}

void TaskOrchestrator::workerLoop(ObjectivePlan plan, CancellationToken token) {
    for (std::size_t idx = plan.current_index; idx < plan.steps.size(); ++idx) {
        // Handle pause or immediate cancellation
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [&]() { return !pause_requested_ || token.isCancelled(); });
            if (token.isCancelled()) {
                state_ = OrchestratorState::CANCELLED;
                current_step_desc_ = "Cancelled";
                current_skill_.clear();
                done_cv_.notify_all();
                return;
            }
            plan.current_index = idx;
            current_step_desc_ = plan.steps[idx].description;
            current_skill_ = plan.steps[idx].proposal.skill;
            active_plan_ = plan;
        }

        int pacing = step_pacing_ms_.load(std::memory_order_relaxed);
        if (pacing > 0) {
            int slept = 0;
            while (slept < pacing) {
                if (token.isCancelled()) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                slept += 10;
            }
            if (token.isCancelled()) {
                std::lock_guard<std::mutex> lock(mutex_);
                state_ = OrchestratorState::CANCELLED;
                done_cv_.notify_all();
                return;
            }
        }

        // Execute with bounded retries (never endlessly repeat failed actions)
        SkillResult res;
        for (int attempt = 1; attempt <= cfg_.max_skill_retries; ++attempt) {
            if (token.isCancelled()) break;
            plan.steps[idx].attempts = attempt;
            res = skill_engine_.execute(plan.steps[idx].proposal, token);
            if (res.success && res.verified) break;
            Logger::instance().warn("TaskOrchestrator",
                                    "Step failed (attempt " + std::to_string(attempt) + "): " + res.message);
        }

        if (token.isCancelled()) {
            std::lock_guard<std::mutex> lock(mutex_);
            state_ = OrchestratorState::CANCELLED;
            done_cv_.notify_all();
            return;
        }

        if (!res.success || !res.verified) {
            std::lock_guard<std::mutex> lock(mutex_);
            plan.finished = true;
            plan.succeeded = false;
            plan.summary = "Failed at step '" + plan.steps[idx].description + "': " + res.message;
            active_plan_ = plan;
            last_error_ = plan.summary;
            state_ = OrchestratorState::FAILED;
            pushEventUnlocked("FAILED: " + plan.summary);
            TaskPlanner::saveCheckpoint(plan, cfg_.state_checkpoint_file);
            done_cv_.notify_all();
            return;
        }

        plan.steps[idx].completed = true;
        plan.steps[idx].verified = res.verified;
        plan.current_index = idx + 1;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            active_plan_ = plan;
            pushEventUnlocked("Verified [" + std::to_string(idx + 1) + "/" + std::to_string(plan.steps.size()) + "] " + res.message);
        }
        TaskPlanner::saveCheckpoint(plan, cfg_.state_checkpoint_file);
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        plan.finished = true;
        plan.succeeded = true;
        plan.summary = "Objective completed and verified: " + plan.objective_text;
        active_plan_ = plan;
        state_ = OrchestratorState::COMPLETED;
        current_step_desc_ = "Completed";
        current_skill_.clear();
        pushEventUnlocked(plan.summary);
    }
    TaskPlanner::saveCheckpoint(plan, cfg_.state_checkpoint_file);
    done_cv_.notify_all();
}

GameplayStatusSnapshot TaskOrchestrator::statusSnapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    GameplayStatusSnapshot snap;
    snap.state = state_;
    snap.connected = conn_.isConnected();
    snap.live_minecraft_server = conn_.isLiveMinecraftServer();
    snap.backend_name = conn_.backendName();
    snap.current_step_description = current_step_desc_;
    snap.current_skill = current_skill_;
    snap.last_error = last_error_;
    snap.player = perception_.playerState();

    if (active_plan_) {
        snap.objective = active_plan_->objective_text;
        snap.total_steps = active_plan_->steps.size();
        for (const auto& s : active_plan_->steps) {
            if (s.completed && s.verified) snap.completed_steps++;
        }
    }
    for (const auto& e : events_) {
        snap.recent_events.push_back(e);
    }
    return snap;
}

std::optional<ObjectivePlan> TaskOrchestrator::currentPlanCopy() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return active_plan_;
}

} // namespace mcmind
