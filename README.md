# MinecraftLLM

**MinecraftLLM** is a strictly **text-to-text** C++20 Minecraft AI built around `Qwen/Qwen3.5-9B`. It combines natural conversation, structured non-visual autonomous Minecraft gameplay, and a privacy-filtered collective Minecraft knowledge store—with zero image, screenshot, video, or OCR pipelines.

## Key Capabilities

- **Strict Text-to-Text `Qwen/Qwen3.5-9B` Core**: Runtime `TextOnlyGuard` blocks any multimodal payload (`image_url`, `video_url`, base64 images) and validates text-only launch flags (`vllm serve ... --language-model-only` or `llama-server` without `--mmproj`).
- **Concurrent Chat & Autonomous Gameplay**: Ask normal questions or Minecraft mechanics questions while the background C++20 task worker executes objectives without interrupting gameplay.
- **Structured Perception & 3D Navigation**: Tracks epistemic block confidence (`CONFIRMED`, `RECENT`, `HISTORICAL`, `ESTIMATED`, `UNKNOWN`), runs 3D Weighted A* pathfinding avoiding lava and walls, validates every skill against a strict JSON schema, and checkpoints progress for post-restart recovery.
- **Privacy-Safe Collective Knowledge**: Isolates private per-user SQLite databases from a persistent shared Minecraft knowledge database protected by `PrivacyFilter`, `InjectionGuard`, version scoping (`1.21.4`), `UNVERIFIED -> TESTING -> VERIFIED` promotion, and revision rollback.
- **Text-Only LoRA Pipeline**: Reproducible Python dataset validator, `Qwen3_5ForCausalLM` LoRA trainer (with `merge_and_unload()` export for vLLM parity), and benchmark harness preserving general conversation quality.

## Prerequisites

### Linux / Windows (WSL2 Ubuntu/Debian)
```bash
sudo apt-get update
sudo apt-get install -y build-essential cmake pkg-config \
  libsqlite3-dev nlohmann-json3-dev libcurl4-openssl-dev python3
```

> **Windows users:** Building inside **WSL2 (Ubuntu)** is the fastest zero-friction path and runs the exact commands below. Native MSVC builds require installing `sqlite3`, `nlohmann-json`, and `curl` via `vcpkg`.

## Build & Verify

```bash
# 1. Configure & compile (C++20, Release)
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j

# 2. Run the full C++20 unit, integration & benchmark suite (75 checks)
ctest --test-dir build --output-on-failure

# 3. Validate the sample text-only training dataset
python3 training/validate_dataset.py --dataset data/training/sample_text_only_sft.jsonl
```

## Start Commands

### Option A — Quick Start (Local Test Harness & Offline Knowledge)
Run immediately without a GPU to test chat routing, Minecraft 1.21.4 knowledge, autonomous gameplay inside the deterministic 3D voxel test harness, and persistent shared memory:

```bash
# Run startup health check
./build/minecraft_llm --config config --check

# Launch interactive CLI
./build/minecraft_llm --config config --user player1
```

### Option B — Full Text-to-Text Mode with Live `Qwen/Qwen3.5-9B`
Start a local text-only OpenAI-compatible inference server on port `8000` (choose **vLLM** for GPU servers or **llama.cpp** for quantized GGUF), then launch `minecraft_llm`:

**With vLLM (recommended on 24 GB+ VRAM GPUs, BF16):**
```bash
vllm serve Qwen/Qwen3.5-9B \
  --port 8000 \
  --tensor-parallel-size 1 \
  --max-model-len 262144 \
  --reasoning-parser qwen3 \
  --language-model-only
```

**With llama.cpp (quantized GGUF — omit `--mmproj` to enforce text-only):**
```bash
llama-server -m Qwen3.5-9B-Q4_K_M.gguf --port 8000 --ctx-size 32768
```

**Then launch MinecraftLLM in a second terminal:**
```bash
./build/minecraft_llm --config config --user player1
```

Optional API key (only needed for remote OpenAI-compatible endpoints):
```bash
export MINECRAFT_LLM_API_KEY="your-key-here"
```

## Interactive CLI Commands

| Command | Action |
| :--- | :--- |
| `<any message>` | Chat naturally or ask Minecraft questions without interrupting gameplay |
| `/start <objective>` | Start an autonomous objective (e.g. `/start Get iron armor`, `/start Build a starter base`) |
| `/status` | Show live model, connection, vitals, inventory, and memory status |
| `/plan` | Inspect active plan steps and post-action verification state |
| `/pause` / `/resume` | Pause or resume active gameplay |
| `/stop` | Cancel active gameplay immediately |
| `/share on` / `/share off` | Toggle opt-in global Minecraft knowledge contributions |
| `/knowledge` / `/pending` / `/approve <id>` | Inspect and promote verified collective knowledge |
| `/probe-llm` / `/probe-mc` | Probe the Qwen3.5-9B endpoint or send a real Java Server List Ping |
| `/quit` | Shut down cleanly |

## Project Structure

```text
MinecraftLLM/
├── CMakeLists.txt
├── .gitignore
├── README.md
├── config/                  # Locked model, agent, Minecraft 1.21.4, memory & training configs
├── data/
│   ├── minecraft/           # Verified Minecraft 1.21.4 blocks, items, recipes & mechanics
│   ├── training/            # Sample strictly text-only SFT dataset (.jsonl)
│   ├── benchmarks/          # Intent, knowledge, privacy & injection test suites
│   └── shared_knowledge/    # Runtime SQLite storage (ignored by Git via .gitignore)
├── docs/                    # Architecture, Qwen3.5 text-only compatibility & status notes
├── src/                     # C++20 engine (inference, perception, navigation, skills, memory, CLI)
├── tests/                   # Automated C++20 test & benchmark suite (75 checks)
└── training/                # Python text-only dataset validator, Qwen3.5 LoRA trainer & evaluator
```

## Current Limitations

- **Live Qwen3.5-9B Inference & LoRA Training**: Requires a GPU machine (or quantized GGUF runtime) hosting `Qwen/Qwen3.5-9B`; without a live endpoint, MinecraftLLM transparently falls back to verified local Minecraft 1.21.4 data instead of fabricating responses.
- **Live Minecraft Java Server**: Out of the box, autonomous execution runs against the deterministic local voxel test harness (`TestWorldConnection`). Connecting to an authorized live Minecraft Java 1.21.4 server requires either running a minimal Fabric/Paper NDJSON TCP bridge on port `25580` (`config/minecraft.json`) or enabling [Botcraft](https://github.com/adepierre/Botcraft) (`-DMINECRAFT_LLM_ENABLE_BOTCRAFT=ON`).
- **Cross-Machine Knowledge Sync**: SQLite WAL persists across local sessions and users; multi-machine sync requires configuring `config/memory.json:central_postgres_dsn`.

## Deploying on Render

Render's native runtimes do not include C++20/CMake with `libsqlite3-dev` and `libcurl4-openssl-dev`, so **MinecraftLLM** includes a multi-stage `Dockerfile`, `render.yaml`, and built-in HTTP web server (`--serve`) that binds `0.0.0.0:$PORT` (default `10000`) and serves a text-to-text web chat UI at `/` plus `/health`, `/api/chat`, and `/api/status`.

1. Push the repository to GitHub (including `Dockerfile`, `render.yaml`, `config/`, `data/minecraft/`, and `src/`).
2. In the Render Dashboard, click **New > Web Service**, connect your `MinecraftLLM` repo, and choose **Runtime: Docker** (or use **New > Blueprint** to auto-import `render.yaml`).
3. **Build Command:** Not required in Docker mode—Render builds automatically from `Dockerfile`.
4. **Start Command (Docker Command):** Leave blank to use the `Dockerfile` `CMD`, or enter:
   ```
   /app/minecraft_llm --config config --serve
   ```
5. **Health Check Path:** `/health`
6. **Environment Variables (optional for live Qwen3.5-9B):**
   * `PORT` = `10000`
   * `LLM_BASE_URL` = your external text-only `Qwen/Qwen3.5-9B` OpenAI-compatible `/v1` endpoint (Render's free tier has no GPU)
   * `MINECRAFT_LLM_API_KEY` = API key for that endpoint (if required)

## Which `.json` Files Are Required?

* **Required at runtime:** `config/model.json`, `config/agent.json`, `config/minecraft.json`, `config/memory.json`, and `data/minecraft/mc_1_21_4_knowledge.json`.
* **Optional (training & tests only):** `config/training.json`, `data/benchmarks/eval_suite.json`, and `data/training/sample_text_only_sft.jsonl`.
* **Do not commit:** `data/shared_knowledge/task_checkpoint.json` (auto-created at runtime and ignored via `.gitignore`).
