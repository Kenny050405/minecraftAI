#include "navigation/Pathfinder3D.hpp"

#include <algorithm>
#include <cmath>
#include <queue>
#include <unordered_map>
#include <unordered_set>

namespace mcmind {

namespace {
bool isPassableAndSafe(const Vec3i& pos, const WorldPerception& perception, const KnowledgeBase& kb, bool& is_water) {
    auto ob = perception.getBlockObservation(pos);
    if (ob.confidence == ObservationConfidence::UNKNOWN) return false;
    auto spec = kb.getBlock(ob.block_id);
    if (!spec) return false;
    if (spec->hazard || spec->solid) return false;
    is_water = spec->liquid;
    return true;
}

bool isSolidWalkable(const Vec3i& pos, const WorldPerception& perception, const KnowledgeBase& kb) {
    auto ob = perception.getBlockObservation(pos);
    if (ob.confidence == ObservationConfidence::UNKNOWN) return false;
    auto spec = kb.getBlock(ob.block_id);
    if (!spec) return false;
    return spec->solid && !spec->hazard;
}

bool isHazard(const Vec3i& pos, const WorldPerception& perception, const KnowledgeBase& kb) {
    auto ob = perception.getBlockObservation(pos);
    auto spec = kb.getBlock(ob.block_id);
    return spec && spec->hazard;
}
} // namespace

bool Pathfinder3D::isStandableCell(const Vec3i& pos,
                                   const WorldPerception& perception,
                                   const KnowledgeBase& kb,
                                   bool& out_in_water) {
    bool feet_water = false;
    bool head_water = false;
    if (!isPassableAndSafe(pos, perception, kb, feet_water)) return false;
    if (!isPassableAndSafe({pos.x, pos.y + 1, pos.z}, perception, kb, head_water)) return false;
    if (isHazard({pos.x, pos.y - 1, pos.z}, perception, kb)) return false;

    out_in_water = feet_water || head_water;
    if (out_in_water) return true;
    return isSolidWalkable({pos.x, pos.y - 1, pos.z}, perception, kb);
}

PathResult Pathfinder3D::findPath(const Vec3i& start,
                                  const Vec3i& goal,
                                  const WorldPerception& perception,
                                  const KnowledgeBase& kb,
                                  const PathConfig& cfg,
                                  const CancellationToken& cancel) {
    PathResult result;
    if (start == goal || (cfg.goal_tolerance_blocks > 0 && start.euclidean(goal) <= cfg.goal_tolerance_blocks)) {
        result.reachable = true;
        result.waypoints = {start};
        return result;
    }

    struct OpenNode {
        Vec3i pos;
        double f = 0.0;
        bool operator>(const OpenNode& o) const { return f > o.f; }
    };

    std::priority_queue<OpenNode, std::vector<OpenNode>, std::greater<OpenNode>> open;
    std::unordered_map<Vec3i, double, Vec3iHash> g_score;
    std::unordered_map<Vec3i, Vec3i, Vec3iHash> came_from;
    std::unordered_set<Vec3i, Vec3iHash> closed;

    auto heuristic = [&](const Vec3i& a, const Vec3i& b) {
        return cfg.heuristic_weight * a.euclidean(b);
    };

    g_score[start] = 0.0;
    open.push({start, heuristic(start, goal)});

    static const int kDirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};

    while (!open.empty()) {
        if (cancel.isCancelled()) {
            result.failure_reason = "Pathfinding cancelled";
            return result;
        }
        Vec3i cur = open.top().pos;
        open.pop();

        if (closed.contains(cur)) continue;
        closed.insert(cur);
        result.nodes_expanded++;

        bool reached = (cur == goal) ||
                       (cfg.goal_tolerance_blocks > 0 && cur.euclidean(goal) <= static_cast<double>(cfg.goal_tolerance_blocks));
        if (reached) {
            result.reachable = true;
            result.total_cost = g_score[cur];
            Vec3i trace = cur;
            result.waypoints.push_back(trace);
            while (came_from.contains(trace)) {
                trace = came_from[trace];
                result.waypoints.push_back(trace);
            }
            std::reverse(result.waypoints.begin(), result.waypoints.end());
            return result;
        }

        if (result.nodes_expanded >= cfg.max_nodes_expanded) {
            result.failure_reason = "Exceeded max_nodes_expanded (" + std::to_string(cfg.max_nodes_expanded) + ")";
            return result;
        }

        auto tryNeighbor = [&](const Vec3i& next, double move_cost) {
            if (closed.contains(next)) return;
            bool in_water = false;
            if (!isStandableCell(next, perception, kb, in_water)) return;
            double step_cost = in_water ? move_cost * cfg.water_cost_multiplier : move_cost;
            double tentative_g = g_score[cur] + step_cost;
            if (!g_score.contains(next) || tentative_g < g_score[next]) {
                came_from[next] = cur;
                g_score[next] = tentative_g;
                open.push({next, tentative_g + heuristic(next, goal)});
            }
        };

        for (const auto& d : kDirs) {
            int nx = cur.x + d[0];
            int nz = cur.z + d[1];

            // 1. Flat step
            tryNeighbor({nx, cur.y, nz}, 1.0);

            // 2. 1-block step up (requires clearance at cur.y+2)
            bool dummy_w = false;
            if (isPassableAndSafe({cur.x, cur.y + 2, cur.z}, perception, kb, dummy_w)) {
                tryNeighbor({nx, cur.y + 1, nz}, cfg.step_up_cost);
            }

            // 3. Controlled drop down up to safe_fall_distance
            bool drop_clear = isPassableAndSafe({nx, cur.y, nz}, perception, kb, dummy_w) &&
                              isPassableAndSafe({nx, cur.y + 1, nz}, perception, kb, dummy_w);
            if (drop_clear) {
                for (int drop = 1; drop <= cfg.safe_fall_distance; ++drop) {
                    Vec3i landed{nx, cur.y - drop, nz};
                    bool w = false;
                    if (isStandableCell(landed, perception, kb, w)) {
                        tryNeighbor(landed, 1.0 + 0.35 * drop);
                        break;
                    }
                    // If solid block blocks falling further, stop checking deeper
                    if (isSolidWalkable(landed, perception, kb) || isHazard(landed, perception, kb)) {
                        break;
                    }
                }
            }

            // 4. 1-block horizontal jump across small safe gap (never jump over solid obstruction)
            int jx = cur.x + 2 * d[0];
            int jz = cur.z + 2 * d[1];
            bool mid_ok = isPassableAndSafe({nx, cur.y, nz}, perception, kb, dummy_w) &&
                          isPassableAndSafe({nx, cur.y + 1, nz}, perception, kb, dummy_w) &&
                          !isHazard({nx, cur.y - 1, nz}, perception, kb);
            if (mid_ok && !isSolidWalkable({nx, cur.y - 1, nz}, perception, kb)) {
                tryNeighbor({jx, cur.y, jz}, cfg.jump_gap_cost);
            }
        }
    }

    result.failure_reason = "No valid Minecraft-traversable 3D path exists from " + start.toString() + " to " + goal.toString();
    return result;
}

} // namespace mcmind
