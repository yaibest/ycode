#!/usr/bin/env python3
"""A stand-in for omp for the quota test (batch 13 step 4): `usage --json` prints its accounts' limits as omp 19.4.8 does
(pretty printed, over several lines). Anything else: nothing."""
import json, sys

if sys.argv[1:3] == ["usage", "--json"]:
    print(json.dumps({"generatedAt": 1796743241199, "reports": [
        {"provider": "openai-codex", "limits": [
            {"id": "openai-codex:primary", "label": "5 hours", "window": {"id": "5h", "durationMs": 18000000, "resetsAt": 4102444800000},
             "amount": {"used": 0, "limit": 100, "usedFraction": 0.25, "unit": "percent"}, "status": "ok"},
            {"id": "openai-codex:secondary", "label": "7 days", "window": {"id": "7d", "durationMs": 604800000, "resetsAt": 4103049600000},
             "amount": {"usedFraction": 0.08, "unit": "percent"}, "status": "ok"}],
         "metadata": {"planType": "plus"}}]}, indent=2))
