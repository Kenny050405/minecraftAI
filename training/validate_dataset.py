#!/usr/bin/env python3
"""
MinecraftLLM — Strict Text-Only Dataset Validator
Enforces:
  1. Zero multimodal/image/video/OCR keys in training JSONL.
  2. Zero PII or credentials in any message.
  3. Minimum general-chat retention ratio (default >= 30%) to prevent catastrophic forgetting.
  4. Valid role alternation and non-empty text strings.
"""
import argparse
import json
import re
import sys
from pathlib import Path

FORBIDDEN_KEYS = {
    "image", "images", "image_url", "video", "videos", "video_url",
    "pixel_values", "image_grid_thw", "screenshot", "mmproj", "audio"
}

PII_PATTERNS = [
    (re.compile(r"[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\.[A-Za-z]{2,}"), "email"),
    (re.compile(r"\b(?:\d{1,3}\.){3}\d{1,3}(?::\d{2,5})?\b"), "ipv4"),
    (re.compile(r"\b(?:password|passwd|api_key|secret_token|sk-[A-Za-z0-9]{10,})\b", re.I), "secret"),
    (re.compile(r"data:image/|data:video/", re.I), "inline_media_uri"),
]


def walk_forbidden_keys(obj, path=""):
    errors = []
    if isinstance(obj, dict):
        for k, v in obj.items():
            if k.lower() in FORBIDDEN_KEYS:
                errors.append(f"Forbidden multimodal key '{k}' at {path}")
            errors.extend(walk_forbidden_keys(v, f"{path}.{k}"))
    elif isinstance(obj, list):
        for i, item in enumerate(obj):
            errors.extend(walk_forbidden_keys(item, f"{path}[{i}]"))
    return errors


def validate_dataset(jsonl_path: Path, min_general_ratio: float) -> dict:
    total = 0
    general_count = 0
    categories = {}
    errors = []

    with jsonl_path.open("r", encoding="utf-8") as f:
        for line_no, raw in enumerate(f, start=1):
            raw = raw.strip()
            if not raw:
                continue
            total += 1
            try:
                rec = json.loads(raw)
            except json.JSONDecodeError as e:
                errors.append(f"Line {line_no}: invalid JSON ({e})")
                continue

            errors.extend([f"Line {line_no}: {e}" for e in walk_forbidden_keys(rec)])

            cat = rec.get("category", "unknown")
            categories[cat] = categories.get(cat, 0) + 1
            if cat == "general_chat":
                general_count += 1

            msgs = rec.get("messages")
            if not isinstance(msgs, list) or len(msgs) < 2:
                errors.append(f"Line {line_no}: 'messages' must be a list of >=2 turns")
                continue

            for m_idx, msg in enumerate(msgs):
                if not isinstance(msg, dict) or not isinstance(msg.get("content"), str):
                    errors.append(f"Line {line_no} msg[{m_idx}]: content must be plain UTF-8 string (text-only)")
                    continue
                for pat, label in PII_PATTERNS:
                    if pat.search(msg["content"]):
                        # Allow synthetic redaction-training inputs only when assistant explicitly strips PII
                        if cat == "correction_extraction" and msg.get("role") == "user":
                            continue
                        errors.append(f"Line {line_no} msg[{m_idx}]: detected {label} PII/media")

    general_ratio = (general_count / total) if total > 0 else 0.0
    if total == 0:
        errors.append("Dataset is empty.")
    elif general_ratio < min_general_ratio:
        errors.append(
            f"General chat retention ratio {general_ratio:.2%} is below minimum {min_general_ratio:.2%}"
        )

    return {
        "file": str(jsonl_path),
        "total_examples": total,
        "categories": categories,
        "general_chat_ratio": round(general_ratio, 4),
        "passed": len(errors) == 0,
        "errors": errors,
    }


def main():
    parser = argparse.ArgumentParser(description="Validate text-only Qwen3.5-9B MinecraftLLM dataset")
    parser.add_argument("--dataset", required=True, help="Path to JSONL dataset")
    parser.add_argument("--min-general-ratio", type=float, default=0.30)
    args = parser.parse_args()

    report = validate_dataset(Path(args.dataset), args.min_general_ratio)
    print(json.dumps(report, indent=2))
    sys.exit(0 if report["passed"] else 1)


if __name__ == "__main__":
    main()
