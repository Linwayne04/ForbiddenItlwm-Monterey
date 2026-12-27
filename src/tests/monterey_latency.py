"""Synthetic tests for privacy-preserving Monterey AirDrop timings."""
from pathlib import Path
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from monterey_latency import row, summarize


def event(t, key, code):
    return (f"2026-01-01 01:02:{t} I  sharingd[123] [AirDrop] "
            f"SFOperationCallBack (<{key}>{{kind = Sender}}, event = {code}, results = secret)")


rows = [row(x) for x in summarize([
    event("00.000", "0x01", "Connecting"),
    event("00.100", "0x02", "Connecting"),
    event("00.125", "0x01", "WaitForAnswer"),
    event("00.131", "0x01", "WaitForAnswer"),
    event("00.200", "0x01", "Started"),
    event("00.250", "0x01", "Progress"),
    event("00.500", "0x02", "Cancelled"),
    event("03.500", "0x01", "Progress").replace("Sender", "Receiver"),
    event("05.250", "0x01", "Progress"),
    event("05.750", "0x01", "Finished"),
    event("06.000", "0x01", "Connecting"),
    event("06.200", "0x03", "Finished"),
    event("07.000", "0x04", "Connecting"),
    event("07.150", "0x04", "WaitForAnswer"),
    event("12.150", "0x04", "ErrorOccured"),
    "private content",
])]
assert len(rows) == 4 and all("secret" not in r and "0x" not in r for r in rows)
assert rows[0].split()[1:] == ["Cancelled", "-", "-", "-", "0.400", "connect", "-"]
assert rows[1].split()[1:] == ["Finished", "0.200", "5.000", "0.500", "5.750", "done", "0.075"]
assert rows[2].split()[1:] == ["ErrorOccured", "-", "-", "-", "5.150", "wait", "5.000"]
assert rows[3].split()[1:] == ["incomplete", "-", "-", "-", "-", "connect", "-"]
print("Monterey sender timings, overlapping transfers and missing callbacks passed")
