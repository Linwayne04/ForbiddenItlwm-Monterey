#!/usr/bin/env python3
"""Compare only TCP port 8770 involving this Mac's AWDL IPv6 address."""
from collections import Counter
import ipaddress
import re
import subprocess
import sys
import time

RVICtl = "/Library/Apple/usr/bin/rvictl"

def run(*args):
    return subprocess.run(args, capture_output=True, text=True, timeout=25)

def iphone_id():
    result = run("xcrun", "xctrace", "list", "devices")
    physical = False
    matches = set()
    for line in (result.stdout + "\n" + result.stderr).splitlines():
        if line.startswith("=="):
            physical = line.startswith("== Devices")
        elif physical and "iPhone" in line:
            item = re.search(r"\(([0-9a-fA-F-]{20,48})\)\s*$", line)
            if item:
                matches.add(item[1])
    if len(matches) != 1:
        sys.exit(f"Expected one physical iPhone, found {len(matches)}")
    return matches.pop()

def rvi_names():
    return {x for x in run("ifconfig", "-l").stdout.split() if re.fullmatch(r"rvi\d+", x)}

def summarize(output, addresses):
    packets = {}
    for line in output.splitlines():
        m = re.search(r"\bIP6 ([\w:.%]+) > ([\w:.%]+): Flags \[([^\]]+)\]", line)
        if not m:
            continue
        try:
            src, sport = m[1].rsplit(".", 1)
            dst, dport = m[2].rsplit(".", 1)
            src = str(ipaddress.IPv6Address(src.split("%", 1)[0]))
            dst = str(ipaddress.IPv6Address(dst.split("%", 1)[0]))
        except ValueError:
            continue
        direction = "Mac out" if src in addresses else "Mac in" if dst in addresses else None
        if direction is None or (sport != "8770" and dport != "8770"):
            continue
        seq = re.search(r"\bseq (\d+(?::\d+)?)", line)
        ack = re.search(r"\back (\d+)", line)
        length = re.search(r"\blength (\d+)", line)
        category = "SYN-ACK" if "S" in m[3] and "." in m[3] else "SYN" if "S" in m[3] else "RST" if "R" in m[3] else "data" if length and int(length[1]) else "other"
        signature = (src, sport, dst, dport, m[3], seq[1] if seq else "", ack[1] if ack else "", length[1] if length else "")
        packets[signature] = (direction, category)
    return packets

def main():
    serial = iphone_id()
    addresses = {
        str(ipaddress.IPv6Address(a)) for a in re.findall(r"inet6 (fe80::[^% ]+)", run("ifconfig","awdl0").stdout)
    }
    if not addresses:
        sys.exit("No AWDL link-local address")
    before = rvi_names()
    if before:
        sys.exit("Existing remote capture interface present, left untouched")
    started = False
    captures = []
    outputs = []
    try:
        result = run(RVICtl, "-s", serial)
        created = rvi_names() - before
        started = bool(created) or "succeeded" in (result.stdout + result.stderr).lower()
        if len(created) != 1:
            messages = result.stdout + result.stderr
            reason = (
                "USB trust or locked-phone restriction" if re.search(r"trust|pair|lock", messages, re.I) else
                "remote capture service not available" if re.search(r"service|connect|error|failed", messages, re.I) else
                "remote interface was not created")
            sys.exit("RVI start: " + reason)
        remote = created.pop()
        filter_expr = "ip6 and tcp port 8770 and (" + " or ".join("host " + a for a in sorted(addresses)) + ")"
        for interface in ("awdl0", remote):
            captures.append(subprocess.Popen(
                ["/usr/sbin/tcpdump","-i",interface,"-nn","-S","-l","-s","112",filter_expr],
                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
            ))
        time.sleep(int(sys.argv[1]) if len(sys.argv)>1 else 30)
        for capture in captures:
            if capture.poll() is None:
                capture.terminate()
        for capture in captures:
            output, diagnostic = capture.communicate(timeout=8)
            if "listening on" not in diagnostic:
                print("A capture interface did not start; packet comparison is inconclusive")
            outputs.append(summarize(output, addresses))
        mac, phone = outputs
        for name, records in (("Mac", mac), ("iPhone RVI", phone)):
            for key, value in sorted(Counter(records.values()).items()):
                print(name, *key, value)
        for key, value in sorted(Counter(mac[k] for k in mac.keys() & phone.keys()).items()):
            print("seen on both", *key, value)
        if not phone:
            print("No matched iPhone RVI packets. This does not establish whether RVI exposes AWDL traffic.")
    finally:
        for capture in captures:
            if capture.poll() is None:
                capture.terminate()
        if started:
            result = run(RVICtl, "-x", serial)
            print("Temporary RVI removed:", not bool(rvi_names() - before))

if __name__ == "__main__":
    main()
