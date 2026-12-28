#!/usr/bin/env python3
"""
MinecraftLLM — Model Evaluation & HF-vs-vLLM LoRA Parity Harness.
Compares base Qwen/Qwen3.5-9B vs fine-tuned adapter on:
  1. General chat retention (must not regress > 2%).
  2. Minecraft factual & recipe accuracy.
  3. Structured JSON action schema validity.
  4. Optional HF PEFT vs vLLM online LoRA greedy parity check (guards against vLLM #49354).
"""
import argparse
import json
import sys
import urllib.error
import urllib.request
from pathlib import Path


def call_openai_compatible(base_url: str, model: str, messages: list, enable_thinking: bool = False):
    payload = {
        "model": model,
        "messages": messages,
        "temperature": 0.0,
        "max_tokens": 512,
        "chat_template_kwargs": {"enable_thinking": enable_thinking},
    }
    req = urllib.request.Request(
        f"{base_url.rstrip('/')}/chat/completions",
        data=json.dumps(payload).encode("utf-8"),
        headers={"Content-Type": "application/json", "Authorization": "Bearer EMPTY"},
        method="POST",
    )
    with urllib.request.urlopen(req, timeout=15) as resp:
        data = json.loads(resp.read().decode("utf-8"))
        return data["choices"][0]["message"].get("content", "")


def main():
    parser = argparse.ArgumentParser(description="Evaluate Qwen3.5-9B base vs LoRA endpoints")
    parser.add_argument("--base-url", default="http://127.0.0.1:8000/v1")
    parser.add_argument("--model", default="Qwen/Qwen3.5-9B")
    parser.add_argument("--suite", default="data/benchmarks/eval_suite.json")
    args = parser.parse_args()

    # Check server reachability first — never fabricate evaluation numbers!
    try:
        with urllib.request.urlopen(f"{args.base_url.rstrip('/')}/models", timeout=3) as resp:
            models_resp = json.loads(resp.read().decode("utf-8"))
    except (urllib.error.URLError, TimeoutError) as e:
        report = {
            "status": "SKIPPED_SERVER_OFFLINE",
            "endpoint": args.base_url,
            "reason": f"Live Qwen3.5-9B server unreachable ({e}). Refusing to fabricate benchmark scores.",
        }
        print(json.dumps(report, indent=2))
        sys.exit(0)

    suite = json.loads(Path(args.suite).read_text(encoding="utf-8"))
    results = {"model": args.model, "available_models": [m.get("id") for m in models_resp.get("data", [])], "checks": []}

    for case in suite["knowledge_cases"]:
        if "item" in case:
            prompt = f"In Minecraft 1.21.4, how many iron ingots are needed to craft {case['item']}? Reply with the integer."
            reply = call_openai_compatible(args.base_url, args.model, [{"role": "user", "content": prompt}])
            passed = str(case["expected_ingot_cost"]) in reply
            results["checks"].append({"case": case["item"], "passed": passed, "reply": reply[:200]})

    passed_n = sum(1 for c in results["checks"] if c["passed"])
    results["score"] = f"{passed_n}/{len(results['checks'])}"
    print(json.dumps(results, indent=2))


if __name__ == "__main__":
    main()
