#pragma once

#include "core/Types.hpp"
#include "minecraft/KnowledgeBase.hpp"
#include "perception/WorldPerception.hpp"

#include <string>
#include <vector>

namespace mcmind {

struct PathConfig {
    int max_nodes_expanded = 4000;
    int safe_fall_distance = 3;
    double heuristic_weight = 1.2; // Weighted A*
    double water_cost_multiplier = 2.4;
    double step_up_cost = 1.4;
    double jump_gap_cost = 2.2;
    int goal_tolerance_blocks = 0; // 0 = exact cell, >0 = arrive within reach radius
};

struct PathResult {
    bool reachable = false;
    std::vector<Vec3i> waypoints; // includes start..end
    double total_cost = 0.0;
    int nodes_expanded = 0;
    std::string failure_reason;
};

class Pathfinder3D {
public:
    static PathResult findPath(const Vec3i& start,
                               const Vec3i& goal,
                               const WorldPerception& perception,
                               const KnowledgeBase& kb,
                               const PathConfig& cfg = PathConfig{},
                               const CancellationToken& cancel = CancellationToken{});

    static bool isStandableCell(const Vec3i& pos,
                                const WorldPerception& perception,
                                const KnowledgeBase& kb,
                                bool& out_in_water);
};

} // namespace mcmind
