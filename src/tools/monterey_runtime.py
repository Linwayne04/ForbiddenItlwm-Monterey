#!/usr/bin/env python3
"""Record the loaded build and AWDL counters before or after a local transfer."""
import plistlib
import re
import subprocess
import sys
from pathlib import Path

def run(*args):
    return subprocess.check_output(args, text=True)

project = Path(__file__).resolve().parents[2]
probe = Path(sys.argv[1]) if len(sys.argv) > 1 else project / "build/Monterey7265Probe.kext"
bundle = probe / "Contents"
info = plistlib.loads((bundle / "Info.plist").read_bytes())
version = info["CFBundleVersion"]
executable = bundle / "MacOS" / info["CFBundleExecutable"]
uuid = run("dwarfdump", "--uuid", str(executable)).split()[1]
loaded = run("kmutil", "showloaded")
match = next((line for line in loaded.splitlines() if info["CFBundleIdentifier"] in line), None)
print(run("sysctl", "-n", "kern.boottime").strip())
print(f"Expected {version} {uuid}")
print("Loaded", match.strip() if match else "absent")
print("AWDL", next((line for line in run("ifconfig").splitlines() if line.startswith("awdl0:")), "absent"))
keys = ("ProbeVersion", "StandaloneState", "ActualPhyChan", "ActualPhyBw",
        "TxState", "TxBaState", "TxBaEnabled", "TxBaReqsSent", "TxBaAnswersRx",
        "BaPeerCount", "TxBaStaId", "BaQuarantined", "BaCmdBlocked", "TxBaStaStatus",
        "RxBaState", "RxBaEnabled", "RxBaActiveTids", "RxBaAddPeerStatus", "RxBaStatus",
        "RxBaTidsSta3", "RxBaTidsSta4", "RxBaSessions", "RxAmpduFrames", "FwErrId", "FwErrData1", "FwErrHcmd",
        "TxBaWarmupFrames", "TxBaIdleCloses", "RxDelba", "TxBaLastDelbaReason",
        "TxAggRingQueued", "TxRingQueued", "TxAggSingleFail", "TxAggBarsSent",
        "TxAmsduSupported", "TxAmsduEnabled", "TxAmsduAgreed", "TxAmsduPairs", "TxAmsduFallback",
        "TxAggSub", "TxAggMax", "TxAggBaAcked", "TxAggBaTxed", "TxAggStalls",
        "RxAmsduSub", "RxDupDropped", "LastResetReason", "PeerTlvOk", "PeerTlvLen", "PsfSent", "RxAwdlFwd",
        "RxDataFwd", "TxDataSub", "TxDataOk", "TxDataFail", "SwErrCount", "PeerCachePosted", "PeerCachePostFailed", "UnicastRateMbps", "TxDataRetryLimit", "StandaloneChan", "AwStartSent", "PeerTimingSamples", "PaceQueued", "PaceSubmitted", "PaceDropped", "BroadcastMICaptured", "BroadcastMISent", "UnicastMICaptured", "UnicastMISent", "NativeMIRejected", "AntennaOverride", "PeerLinkStats", "UnicastCompletions", "UnicastAckMisses", "UnicastBtKills", "UnicastAirUS", "ShortUnicastBudget")
registry = run("ioreg", "-r", "-c", "AirportItlwm", "-d", "1")
for key in keys:
    value = re.search(r'"ITL7265' + key + r'"\s*=\s*(\d+|"[^"]*"|Yes|No)', registry)
    print("ITL7265" + key, value[1] if value else "absent")
if not match or uuid.lower() not in match.lower() or f"({version})" not in match:
    sys.exit("Running build differs from the on-disk probe")
