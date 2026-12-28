# MinecraftLLM — Architecture Overview

## Strict Separation of Concerns
1. **Qwen Intelligence Core (`src/inference/`)**: Strictly text-only OpenAI-compatible HTTP client (`QwenClient`) guarded by `TextOnlyGuard` (rejecting any `image_url`, `video_url`, `pixel_values`, `mmproj`, or multimodal content arrays before bytes leave the process).
2. **Deterministic C++20 Autonomous Engine (`src/networking/`, `src/perception/`, `src/navigation/`, `src/skills/`, `src/planning/`, `src/execution/`)**:
   - **Connectivity**: `IMinecraftConnection` abstracts live Minecraft Java TCP bridge (`TcpBridgeConnection` with explicit version handshake), native Java Server List Ping (`McProtocol`), optional Botcraft (`adepierre/Botcraft`, supporting MC 1.12.2–26.4.1 with `-DMINECRAFT_LLM_ENABLE_BOTCRAFT=ON`), and a clearly labeled local deterministic 3D voxel test harness (`TestWorldConnection`).
   - **Structured Perception**: Tracks epistemic confidence (`CONFIRMED`, `RECENT`, `HISTORICAL`, `ESTIMATED`, `UNKNOWN`) and serializes compact non-visual world snapshots.
   - **3D Navigation**: Weighted A* checking 2-block player clearance, step-up headroom, safe fall height (`<=3` blocks), water swim penalty, and strict lava hazard avoidance.
   - **Skills & ActionSchema**: Whitelisted safe skill schema blocking arbitrary code/shell injection; every skill enforces preconditions and post-action verification.
   - **TaskOrchestrator**: Thread-safe background worker with atomic `CancellationToken`, pause/resume condition variable, bounded retries, and JSON restart checkpoints that mark old perceptions `HISTORICAL` and re-observe live world state before continuing.
3. **Concurrent Conversation Engine (`src/conversation/`)**: Routes 9 distinct intents (`ORDINARY_CHAT`, `MINECRAFT_QUESTION`, `STATUS_QUERY`, `NEW_OBJECTIVE`, `MODIFY_OBJECTIVE`, `PAUSE_STOP`, `RESUME`, `REMEMBER_PRIVATE`, `CONTRIBUTE_GLOBAL`) so ordinary chat and Minecraft questions never interrupt active gameplay.
4. **Dual-Database Memory Architecture (`src/memory/`, `src/shared_knowledge/`)**:
   - **Private Memory**: Per-user isolated SQLite database (`private_<user_id>.db`) storing preferences and private chat turns; architecturally disconnected from global knowledge.
   - **Global Shared Minecraft Knowledge**: Persistent WAL-mode SQLite database (`global_minecraft_knowledge.db`) storing zero contributor PII and zero raw conversations, enforcing `PrivacyFilter` + `InjectionGuard` + Minecraft KB contradiction checks + deduplication + `UNVERIFIED -> TESTING -> VERIFIED / DEPRECATED / REJECTED` lifecycle + full revision history with rollback.
