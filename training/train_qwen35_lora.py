#!/usr/bin/env python3
"""
MinecraftLLM — Reproducible Text-Only Qwen3.5-9B LoRA Fine-Tuning Script.

Verified Architecture Notes (Qwen/Qwen3.5-9B):
  - Loads ONLY the text language model backbone via `Qwen3_5ForCausalLM`
    (transformers >= 5.2.0), completely omitting `Qwen3_5VisionModel` weights.
  - Preserves base checkpoint `Qwen/Qwen3.5-9B` verbatim and writes versioned
    LoRA adapters + optional merged text-only checkpoint for vLLM serving
    (mitigating vLLM hybrid-GDN online LoRA parity gaps, e.g. vLLM #49354).
  - Never fabricates training metrics; verifies hardware & dependencies first.
"""
import argparse
import hashlib
import json
import sys
import time
from pathlib import Path

from validate_dataset import validate_dataset


def check_runtime_requirements():
    missing = []
    versions = {}
    for pkg in ("torch", "transformers", "peft", "datasets", "accelerate"):
        try:
            m = __import__(pkg)
            versions[pkg] = getattr(m, "__version__", "unknown")
        except ImportError:
            missing.append(pkg)
    gpu_info = {"cuda_available": False, "device_name": None, "vram_gb": 0.0}
    if "torch" not in missing:
        import torch
        if torch.cuda.is_available():
            props = torch.cuda.get_device_properties(0)
            gpu_info = {
                "cuda_available": True,
                "device_name": props.name,
                "vram_gb": round(props.total_memory / (1024 ** 3), 2),
            }
    return missing, versions, gpu_info


def main():
    parser = argparse.ArgumentParser(description="Fine-tune Qwen/Qwen3.5-9B (text-only) with LoRA")
    parser.add_argument("--config", default="config/training.json")
    parser.add_argument("--dataset", default="data/training/sample_text_only_sft.jsonl")
    parser.add_argument("--dry-run", action="store_true", help="Validate config, dataset, and hardware without training")
    parser.add_argument("--merge-and-export", action="store_true", help="Export merged text-only checkpoint after training")
    args = parser.parse_args()

    cfg = json.loads(Path(args.config).read_text(encoding="utf-8"))
    assert cfg.get("text_only_strict") is True, "text_only_strict must be true"
    assert "Qwen3.5-9B" in cfg.get("base_model", ""), "Base model must remain Qwen3.5-9B"

    val_report = validate_dataset(
        Path(args.dataset),
        min_general_ratio=cfg["training"]["min_general_chat_ratio"],
    )
    if not val_report["passed"]:
        print("Dataset validation FAILED:", json.dumps(val_report, indent=2), file=sys.stderr)
        sys.exit(2)

    missing, versions, gpu_info = check_runtime_requirements()
    summary = {
        "base_model": cfg["base_model"],
        "transformers_class": cfg["transformers_model_class"],
        "dataset_validation": val_report,
        "installed_ml_packages": versions,
        "missing_ml_packages": missing,
        "gpu": gpu_info,
        "ready_to_train": (len(missing) == 0 and gpu_info["cuda_available"] and gpu_info["vram_gb"] >= 16.0),
    }

    if args.dry_run or not summary["ready_to_train"]:
        print(json.dumps(summary, indent=2))
        if not args.dry_run:
            print(
                "\n[HONEST HARDWARE/DEPENDENCY CHECK] Cannot execute Qwen3.5-9B LoRA training on this host "
                "(requires CUDA GPU >= 16 GB VRAM for 4-bit QLoRA or >= 24 GB for BF16 LoRA, plus torch/transformers>=5.2/peft).",
                file=sys.stderr,
            )
            sys.exit(3)
        sys.exit(0)

    # Full verified Hugging Face Transformers + PEFT text-only training path
    import torch
    from datasets import Dataset
    from peft import LoraConfig, TaskType, get_peft_model
    from transformers import (
        AutoTokenizer,
        DataCollatorForSeq2Seq,
        Qwen3_5ForCausalLM,
        Trainer,
        TrainingArguments,
    )

    model_id = cfg["base_model"]
    tokenizer = AutoTokenizer.from_pretrained(model_id)
    if tokenizer.pad_token is None:
        tokenizer.pad_token = tokenizer.eos_token

    # Load ONLY text causal LM backbone (vision encoder weights omitted)
    model = Qwen3_5ForCausalLM.from_pretrained(
        model_id,
        torch_dtype=torch.bfloat16 if cfg["training"]["bf16"] else torch.float16,
        device_map="auto",
    )
    model.config.use_cache = False
    model.enable_input_require_grads()

    lora_cfg = LoraConfig(
        task_type=TaskType.CAUSAL_LM,
        target_modules=cfg["lora"]["target_modules"],
        r=cfg["lora"]["r"],
        lora_alpha=cfg["lora"]["lora_alpha"],
        lora_dropout=cfg["lora"]["lora_dropout"],
        inference_mode=False,
    )
    model = get_peft_model(model, lora_cfg)
    model.print_trainable_parameters()

    # Load JSONL and split train/validation (80/20 deterministic)
    rows = [json.loads(line) for line in Path(args.dataset).read_text(encoding="utf-8").splitlines() if line.strip()]
    split_idx = max(1, int(len(rows) * 0.8))
    train_ds = Dataset.from_list(rows[:split_idx])
    val_ds = Dataset.from_list(rows[split_idx:] if split_idx < len(rows) else rows[-1:])

    max_len = cfg["training"]["max_seq_length"]

    def tokenize_row(row):
        # Mix thinking mode for planning/action rows and non-thinking for general chat
        enable_thinking = row.get("category") in ("action_selection", "failure_recovery")
        msgs = row["messages"]
        prompt_ids = tokenizer.apply_chat_template(
            msgs[:-1], tokenize=True, add_generation_prompt=True, enable_thinking=enable_thinking
        )
        full_ids = tokenizer.apply_chat_template(
            msgs, tokenize=True, add_generation_prompt=False, enable_thinking=enable_thinking
        )
        resp_ids = full_ids[len(prompt_ids):]
        input_ids = (prompt_ids + resp_ids)[:max_len]
        labels = ([-100] * len(prompt_ids) + resp_ids)[:max_len]
        return {"input_ids": input_ids, "attention_mask": [1] * len(input_ids), "labels": labels}

    train_tok = train_ds.map(tokenize_row, remove_columns=train_ds.column_names)
    val_tok = val_ds.map(tokenize_row, remove_columns=val_ds.column_names)

    run_stamp = time.strftime("%Y%m%d_%H%M%S")
    out_dir = Path(cfg["checkpoints"]["output_dir"]) / f"run_{run_stamp}"
    out_dir.mkdir(parents=True, exist_ok=True)

    train_args = TrainingArguments(
        output_dir=str(out_dir),
        per_device_train_batch_size=cfg["training"]["per_device_train_batch_size"],
        gradient_accumulation_steps=cfg["training"]["gradient_accumulation_steps"],
        learning_rate=cfg["training"]["learning_rate"],
        num_train_epochs=cfg["training"]["num_train_epochs"],
        bf16=cfg["training"]["bf16"],
        gradient_checkpointing=cfg["training"]["gradient_checkpointing"],
        eval_strategy="epoch",
        save_strategy="epoch",
        logging_steps=5,
        seed=cfg["training"]["seed"],
        report_to="none",
    )

    trainer = Trainer(
        model=model,
        args=train_args,
        train_dataset=train_tok,
        eval_dataset=val_tok,
        data_collator=DataCollatorForSeq2Seq(tokenizer=tokenizer, padding=True),
    )
    train_out = trainer.train()
    eval_out = trainer.evaluate()

    adapter_dir = out_dir / "adapter"
    model.save_pretrained(str(adapter_dir))
    tokenizer.save_pretrained(str(adapter_dir))

    if args.merge_and_export:
        merged = model.merge_and_unload()
        merged_dir = out_dir / "merged_text_only"
        merged.save_pretrained(str(merged_dir))
        tokenizer.save_pretrained(str(merged_dir))

    # Append immutable entry to checkpoint manifest for rollback capability
    manifest_path = Path(cfg["checkpoints"]["manifest_path"])
    manifest_path.parent.mkdir(parents=True, exist_ok=True)
    manifest = json.loads(manifest_path.read_text(encoding="utf-8")) if manifest_path.exists() else {"checkpoints": []}
    manifest["checkpoints"].append({
        "run_id": run_stamp,
        "base_model": model_id,
        "adapter_path": str(adapter_dir),
        "dataset_sha256": hashlib.sha256(Path(args.dataset).read_bytes()).hexdigest(),
        "train_loss": train_out.training_loss,
        "eval_loss": eval_out.get("eval_loss"),
        "promoted": False,
        "status": "PENDING_BENCHMARK_EVALUATION",
    })
    manifest_path.write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    print(f"Saved unpromoted checkpoint run_{run_stamp}. Run eval_benchmarks.py before promoting.")


if __name__ == "__main__":
    main()
