#!/usr/bin/env python3
"""A stand-in for agy (Antigravity's CLI) for the quota test (batch 13 step 4): `-p /usage --output-format json` prints
its plan's groups as agy 1.5.26 does, with no turn; with --spend it answers with a turn and tokens (the guard: ycode
stops asking that way). Anything else: nothing (it is never run as an agent in the tests)."""
import json, sys

args = sys.argv[1:]
if "-p" in args and "/usage" in args:
    spend = "--spend" in args
    print(json.dumps({"conversation_id": "", "status": "SUCCESS", "response": "...", "duration_seconds": 0,
        "num_turns": 1 if spend else 0, "usage": {"input_tokens": 9 if spend else 0, "output_tokens": 0, "total_tokens": 9 if spend else 0},
        "command": {"name": "usage", "data": {"groups": [
            {"name": "Gemini Models", "buckets": [
                {"id": "gemini-weekly", "window": "weekly", "remaining_fraction": 0.86, "reset_time": "2100-01-07T12:00:00Z"},
                {"id": "gemini-5h", "window": "5h", "remaining_fraction": 0.997, "reset_time": "2100-01-01T16:00:00Z"}]},
            {"name": "Claude and GPT models", "buckets": [
                {"id": "3p-weekly", "window": "weekly", "remaining_fraction": 1, "reset_time": "1970-01-01T00:00:00Z"}]}]}}}))
