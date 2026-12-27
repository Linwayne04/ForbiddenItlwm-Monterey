#!/usr/bin/env python3
"""Summarize Monterey AirDrop sender callbacks without printing device identifiers."""
import argparse
from datetime import datetime
import re
import subprocess
import sys

EVENT = re.compile(
    r"^(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d{3}) .*?\bsharingd\b.*?"
    r"SFOperationCallBack \(<(0x[0-9a-fA-F]+)>\{kind = Sender\}, event = (\w+)"
)
END = {"Finished", "Cancelled", "Canceled", "ErrorOccured", "ErrorOccurred", "Failed"}


def summarize(lines):
    """Correlate interleaved callbacks by operation. Discard original log text."""
    active = {}
    for line in lines:
        match = EVENT.search(line)
        if not match:
            continue
        stamp, key, event = match.groups()
        now = datetime.fromisoformat(stamp)
        if event == "Connecting":
            if key in active:
                yield active.pop(key)
            active[key] = {"connect": now, "result": "incomplete"}
        item = active.get(key)
        if not item or now < item["connect"]:
            continue
        if event == "WaitForAnswer" and "start" not in item:
            item.setdefault("wait", now)
        elif event == "Started":
            item.setdefault("start", now)
        elif event == "Progress" and "start" in item:
            previous = item.get("progress", item["start"])
            if now >= previous:
                item["max_gap"] = max(item.get("max_gap", 0), (now - previous).total_seconds())
                item["progress"] = now
        elif event in END:
            item["end"] = now
            item["result"] = event
            yield active.pop(key)
    yield from active.values()


def row(item):
    def elapsed(first, last):
        if first not in item or last not in item or item[last] < item[first]:
            return "-"
        return f'{(item[last] - item[first]).total_seconds():.3f}'

    gap = f'{item["max_gap"]:.3f}' if "max_gap" in item else "-"
    # WaitForAnswer marks a sender state, not delivery at the recipient.
    phase = "transfer" if "start" in item else "wait" if "wait" in item else "connect"
    if item["result"] == "Finished":
        phase = "done"
    wait = elapsed("wait", "start" if "start" in item else "end")
    return "  ".join((item["connect"].isoformat(timespec="seconds"), item["result"],
                      elapsed("connect", "start"), gap, elapsed("progress", "end"),
                      elapsed("connect", "end"), phase, wait))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--minutes", type=int, default=15)
    parser.add_argument("--stdin", action="store_true", help="read compact log lines from stdin")
    args = parser.parse_args()
    if not 1 <= args.minutes <= 1440:
        parser.error("--minutes must be in 1..1440")
    if args.stdin:
        items = list(summarize(sys.stdin))
    else:
        predicate = 'process == "sharingd" AND eventMessage CONTAINS "SFOperationCallBack" AND eventMessage CONTAINS "kind = Sender"'
        with subprocess.Popen(["/usr/bin/log", "show", "--last", f"{args.minutes}m",
                               "--info", "--style", "compact", "--predicate", predicate],
                              text=True, stdout=subprocess.PIPE) as logs:
            items = list(summarize(logs.stdout))
            if logs.wait():
                raise SystemExit("Could not read sharingd events")
    if not items:
        print("No matching sender callbacks in the log interval.")
        return
    print("Connecting (local)   result  start_s  max_progress_gap_s  tail_s  total_s  phase  wait_s")
    for item in sorted(items, key=lambda x: x["connect"]):
        print(row(item))


if __name__ == "__main__":
    main()
