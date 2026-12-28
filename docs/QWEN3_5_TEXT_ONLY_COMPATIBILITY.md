# Qwen/Qwen3.5-9B Text-Only Compatibility & Deployment Verification

## 1. Verified Architecture (`Qwen/Qwen3.5-9B`)
- **License**: Apache 2.0
- **Model Type**: Natively multimodal early-fusion (`qwen3_5`), ~9B dense parameters
- **Hidden / FFN / Vocab**: `hidden_size = 4096`, `intermediate_size = 12288` (SiLU), `vocab_size = 248320` (padded)
- **Hybrid Layer Stack (32 layers)**: `8 × (3 × (Gated DeltaNet linear attention → FFN) → 1 × (Gated Attention full GQA → FFN))`
  - Gated DeltaNet: 16 QK heads, 32 V heads, head dim 128, conv kernel 4
  - Gated Attention: 16 Q heads, 4 KV heads (GQA), head dim 256, RoPE dim 64
- **Native Context Length**: `262,144` tokens (extensible to `1,010,000`)
- **Thinking Mode**: Enabled by default (`<think>\n...\n</think>\n\n`). Legacy Qwen3 `/think` and `/nothink` soft switches are **not** officially supported; toggle thinking cleanly via `chat_template_kwargs={"enable_thinking": false}`.

## 2. Verified Official Text-Only Runtime Support (Disabling Vision Encoder)
| Runtime | Official Text-Only Method | Memory Footprint | Notes |
|---|---|---|---|
| **vLLM** (`>= 0.19` / main) | Pass `--language-model-only` to `vllm serve Qwen/Qwen3.5-9B` | ~18–19 GB BF16 weights + KV cache (24–48 GB GPU recommended) | Skips vision tower & multimodal profiling; pair with `--reasoning-parser qwen3 --enable-auto-tool-choice --tool-call-parser qwen3_coder`. |
| **Hugging Face Transformers** (`>= 5.2.0` / main) | Load `Qwen3_5ForCausalLM.from_pretrained("Qwen/Qwen3.5-9B")` with `AutoTokenizer` | ~18 GB BF16 (or ~10 GB 4-bit) | Loads only `Qwen3_5TextModel` + LM head, skipping `Qwen3_5VisionModel`. Optional `causal_conv1d` and `fla` accelerate DeltaNet layers. |
| **llama.cpp (GGUF)** | Load text GGUF (`Q4_K_M` ~5.3 GB, `Q6_K` ~6.9 GB, `Q8_0` ~8.9 GB) **without** `--mmproj` | ~6–10 GB VRAM or CPU RAM | Vision projector lives in separate `mmproj-*.gguf`; omitting it guarantees strict text-only execution. |

## 3. Verified Fine-Tuning & LoRA Compatibility Caveats
- **Training**: Supported via Hugging Face Transformers + PEFT using `Qwen3_5ForCausalLM` (zero vision encoder loaded).
  - Core attention + MLP LoRA modules: `["q_proj", "k_proj", "v_proj", "o_proj", "gate_proj", "up_proj", "down_proj"]`.
  - Optional Gated DeltaNet linear-attention projections: `in_proj_qkv`, `in_proj_z`, `in_proj_a`, `in_proj_b`, `out_proj`.
  - VRAM budget: ~22 GB BF16 LoRA (Unsloth/PEFT) or ~12–16 GB 4-bit QLoRA.
- **vLLM Online LoRA Parity Caveat**: Upstream vLLM tracked hybrid-GDN LoRA application issues on Qwen3.5 (e.g., `vllm-project/vllm#49354` and `#38085`) where online `--enable-lora` could diverge from Hugging Face PEFT. MinecraftLLM therefore includes:
  1. An explicit `merge_and_unload()` export flag (`--merge-and-export`) in `training/train_qwen35_lora.py` to serve a verified merged text-only checkpoint cleanly in vLLM `--language-model-only`.
  2. Mode routing in `config/model.json` (`CHAT`, `MINECRAFT`, `HYBRID`) that keeps base general chat behavior intact while supporting separate verified checkpoints or adapters.
